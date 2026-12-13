//! Windows-like guest virtual-memory bookkeeping for the FC3 runtime.
//!
//! This is a Rust port of the page-state/allocation policy from runtime/src/mem.c.
//! The process-wide 4 GiB reservation and host mprotect/madvise operations remain
//! behind VmBackend and are not switched into the live C runtime yet.

#![deny(unsafe_op_in_unsafe_fn)]

use core::fmt;
use fc3_abi::GuestAddr;

pub const GUEST_PAGE_SIZE: u32 = 4096;
pub const ALLOCATION_GRANULARITY: u32 = 0x1_0000;
pub const GUEST_PAGE_COUNT: usize = 1 << 20;
pub const ALLOC_START: u32 = 0x0200_0000;
pub const ALLOC_END: u32 = 0xF000_0000;

pub const MEM_COMMIT: u32 = 0x1000;
pub const MEM_RESERVE: u32 = 0x2000;
pub const MEM_DECOMMIT: u32 = 0x4000;
pub const MEM_RELEASE: u32 = 0x8000;
pub const MEM_RESET: u32 = 0x80000;
pub const MEM_TOP_DOWN: u32 = 0x100000;

const STATE_FREE: u8 = 0;
const STATE_RESERVED: u8 = 1;
const STATE_COMMITTED: u8 = 2;
const TYPE_PRIVATE: u8 = 1;
const TYPE_IMAGE: u8 = 2;
const TYPE_DECOMMITTED: u8 = 3;

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
struct PageMeta {
    state: u8,
    protection: u8,
    kind: u8,
    _padding: u8,
    allocation_base: u32,
}

/// Operations that must be applied to the already-reserved host guest arena.
/// A platform implementation can use mprotect/madvise; tests use a no-op backend.
pub trait VmBackend {
    type Error;

    fn commit(&mut self, address: GuestAddr, size: u32) -> Result<(), Self::Error>;
    fn zero(&mut self, address: GuestAddr, size: u32);
    fn release_pages(&mut self, address: GuestAddr, size: u32);
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum VmState {
    Free,
    Reserved,
    Committed,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum VmType {
    None,
    Private,
    Image,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct MemoryRegion {
    pub base_address: GuestAddr,
    pub allocation_base: GuestAddr,
    pub allocation_protect: u32,
    pub region_size: u32,
    pub state: VmState,
    pub protect: u32,
    pub kind: VmType,
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum VmError<E> {
    InvalidAddress,
    AddressOverflow,
    OutOfRange,
    AlreadyAllocated,
    NotReserved,
    NotCommitted,
    InvalidReleaseSize,
    Backend(E),
}

impl<E: fmt::Debug> fmt::Display for VmError<E> {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{self:?}")
    }
}

pub struct GuestVm {
    pages: Vec<PageMeta>,
    allocation_hint: u32,
}

impl Default for GuestVm {
    fn default() -> Self {
        Self::new()
    }
}

impl GuestVm {
    pub fn new() -> Self {
        Self {
            pages: vec![PageMeta::default(); GUEST_PAGE_COUNT],
            allocation_hint: ALLOC_START,
        }
    }

    pub fn allocate<B: VmBackend>(
        &mut self,
        backend: &mut B,
        address: GuestAddr,
        size: u32,
        allocation_type: u32,
        protection: u32,
    ) -> Result<GuestAddr, VmError<B::Error>> {
        if size == 0 {
            return Ok(GuestAddr::NULL);
        }
        if allocation_type & MEM_RESET != 0 {
            return Ok(address);
        }
        if allocation_type & (MEM_COMMIT | MEM_RESERVE) == 0 {
            return Ok(GuestAddr::NULL);
        }

        let mut result = GuestAddr::NULL;
        let mut current_address = address;
        let mut current_size = size;

        if allocation_type & MEM_RESERVE != 0 || current_address.is_null() {
            let (base, length) = if !current_address.is_null() {
                let base = align_down(current_address.0, ALLOCATION_GRANULARITY);
                let end = current_address
                    .0
                    .checked_add(current_size)
                    .ok_or(VmError::AddressOverflow)?;
                let rounded_end = align_up(end, GUEST_PAGE_SIZE).ok_or(VmError::AddressOverflow)?;
                let length = rounded_end
                    .checked_sub(base)
                    .ok_or(VmError::AddressOverflow)?;
                self.ensure_range_free(base, length)?;
                (base, length)
            } else {
                let length =
                    align_up(current_size, GUEST_PAGE_SIZE).ok_or(VmError::AddressOverflow)?;
                let base = if allocation_type & MEM_TOP_DOWN != 0 {
                    self.find_free_top_down(length)?
                } else {
                    self.find_free_hint(length)?
                }
                .ok_or(VmError::OutOfRange)?;
                (base, length)
            };

            self.mark_reserved(base, length, protection as u8);
            if current_address.is_null() {
                current_address = GuestAddr(base);
            }
            if allocation_type & MEM_COMMIT == 0 {
                return Ok(GuestAddr(base));
            }
            current_size = length
                .checked_sub(current_address.0 - base)
                .ok_or(VmError::AddressOverflow)?;
            result = GuestAddr(base);
        }

        if allocation_type & MEM_COMMIT != 0 {
            let start = align_down(current_address.0, GUEST_PAGE_SIZE);
            let end = align_up(
                current_address
                    .0
                    .checked_add(current_size)
                    .ok_or(VmError::AddressOverflow)?,
                GUEST_PAGE_SIZE,
            )
            .ok_or(VmError::AddressOverflow)?;
            self.ensure_not_free(start, end - start)?;
            backend
                .commit(GuestAddr(start), end - start)
                .map_err(VmError::Backend)?;

            let first = (start / GUEST_PAGE_SIZE) as usize;
            let count = ((end - start) / GUEST_PAGE_SIZE) as usize;
            for (index, page) in self.pages.iter_mut().enumerate().skip(first).take(count) {
                if page.state != STATE_COMMITTED {
                    if page.state == STATE_RESERVED && page.kind == TYPE_DECOMMITTED {
                        backend.zero(GuestAddr((index as u32) * GUEST_PAGE_SIZE), GUEST_PAGE_SIZE);
                    }
                    page.state = STATE_COMMITTED;
                }
                page.protection = protection as u8;
                if page.kind == TYPE_DECOMMITTED {
                    page.kind = TYPE_PRIVATE;
                }
            }
            if result.is_null() {
                result = GuestAddr(start);
            }
        }
        Ok(result)
    }

    pub fn free<B: VmBackend>(
        &mut self,
        backend: &mut B,
        address: GuestAddr,
        size: u32,
        free_type: u32,
    ) -> Result<bool, VmError<B::Error>> {
        if address.0 as u64 >= (GUEST_PAGE_COUNT as u64) * GUEST_PAGE_SIZE as u64 {
            return Err(VmError::OutOfRange);
        }
        let first = (address.0 / GUEST_PAGE_SIZE) as usize;
        if free_type & MEM_RELEASE != 0 {
            if size != 0
                || self.pages[first].state == STATE_FREE
                || self.pages[first].allocation_base != address.0
            {
                return Err(VmError::InvalidReleaseSize);
            }
            let mut end = first;
            while end < GUEST_PAGE_COUNT
                && self.pages[end].state != STATE_FREE
                && self.pages[end].allocation_base == address.0
            {
                end += 1;
            }
            let length = ((end - first) as u32) * GUEST_PAGE_SIZE;
            for (index, page) in self.pages.iter().enumerate().take(end).skip(first) {
                if page.state == STATE_COMMITTED {
                    backend.zero(GuestAddr((index as u32) * GUEST_PAGE_SIZE), GUEST_PAGE_SIZE);
                }
            }
            backend.release_pages(address, length);
            self.pages[first..end].fill(PageMeta::default());
            if address.0 < self.allocation_hint {
                self.allocation_hint = align_down(address.0, ALLOCATION_GRANULARITY);
            }
            return Ok(true);
        }

        if free_type & MEM_DECOMMIT != 0 {
            let last = if size == 0 {
                (first + 1..GUEST_PAGE_COUNT)
                    .find(|&p| {
                        self.pages[p].state == STATE_FREE
                            || self.pages[p].allocation_base != self.pages[first].allocation_base
                    })
                    .unwrap_or(GUEST_PAGE_COUNT)
            } else {
                let end = address
                    .0
                    .checked_add(size)
                    .ok_or(VmError::AddressOverflow)?;
                let rounded_end = align_up(end, GUEST_PAGE_SIZE).ok_or(VmError::AddressOverflow)?;
                ((rounded_end / GUEST_PAGE_SIZE) as usize).min(GUEST_PAGE_COUNT)
            };
            for index in first..last {
                if self.pages[index].state == STATE_FREE {
                    break;
                }
                if size == 0
                    && self.pages[index].allocation_base != self.pages[first].allocation_base
                {
                    break;
                }
                if self.pages[index].state == STATE_COMMITTED {
                    backend.zero(GuestAddr((index as u32) * GUEST_PAGE_SIZE), GUEST_PAGE_SIZE);
                    self.pages[index].state = STATE_RESERVED;
                    self.pages[index].kind = TYPE_DECOMMITTED;
                }
            }
            return Ok(true);
        }
        Ok(false)
    }

    pub fn protect(
        &mut self,
        address: GuestAddr,
        size: u32,
        protection: u32,
    ) -> Result<u32, VmError<core::convert::Infallible>> {
        if size == 0 {
            return Err(VmError::OutOfRange);
        }
        let end = address
            .0
            .checked_add(size)
            .ok_or(VmError::AddressOverflow)?;
        let start_page = (address.0 / GUEST_PAGE_SIZE) as usize;
        let end_page = (align_up(end, GUEST_PAGE_SIZE).ok_or(VmError::AddressOverflow)?
            / GUEST_PAGE_SIZE) as usize;
        if end_page > GUEST_PAGE_COUNT {
            return Err(VmError::OutOfRange);
        }
        if self.pages[start_page..end_page]
            .iter()
            .any(|p| p.state != STATE_COMMITTED)
        {
            return Err(VmError::NotCommitted);
        }
        let old = self.pages[start_page].protection as u32;
        for page in &mut self.pages[start_page..end_page] {
            page.protection = protection as u8;
        }
        Ok(old)
    }

    pub fn query(
        &self,
        address: GuestAddr,
    ) -> Result<MemoryRegion, VmError<core::convert::Infallible>> {
        if address.0 as u64 >= (GUEST_PAGE_COUNT as u64) * GUEST_PAGE_SIZE as u64 {
            return Err(VmError::OutOfRange);
        }
        let page_index = (address.0 / GUEST_PAGE_SIZE) as usize;
        let page = self.pages[page_index];
        let mut end = page_index + 1;
        while end < GUEST_PAGE_COUNT {
            let next = self.pages[end];
            if next.state != page.state
                || next.allocation_base != page.allocation_base
                || (page.state == STATE_COMMITTED && next.protection != page.protection)
            {
                break;
            }
            end += 1;
        }
        let state = match page.state {
            STATE_FREE => VmState::Free,
            STATE_RESERVED => VmState::Reserved,
            _ => VmState::Committed,
        };
        let kind = match page.kind {
            TYPE_PRIVATE | TYPE_DECOMMITTED => VmType::Private,
            TYPE_IMAGE => VmType::Image,
            _ => VmType::None,
        };
        Ok(MemoryRegion {
            base_address: GuestAddr((page_index as u32) * GUEST_PAGE_SIZE),
            allocation_base: if page.state == STATE_FREE {
                GuestAddr::NULL
            } else {
                GuestAddr(page.allocation_base)
            },
            allocation_protect: if page.state == STATE_FREE { 0 } else { 4 },
            region_size: ((end - page_index) as u32) * GUEST_PAGE_SIZE,
            state,
            protect: if page.state == STATE_COMMITTED {
                page.protection as u32
            } else {
                0
            },
            kind,
        })
    }

    pub fn mark_image(
        &mut self,
        base: GuestAddr,
        size: u32,
    ) -> Result<(), VmError<core::convert::Infallible>> {
        if size == 0 {
            return Err(VmError::OutOfRange);
        }
        let end = base.0.checked_add(size).ok_or(VmError::AddressOverflow)?;
        let start_page = (base.0 / GUEST_PAGE_SIZE) as usize;
        let end_page = (align_up(end, GUEST_PAGE_SIZE).ok_or(VmError::AddressOverflow)?
            / GUEST_PAGE_SIZE) as usize;
        if end_page > GUEST_PAGE_COUNT {
            return Err(VmError::OutOfRange);
        }
        for page in &mut self.pages[start_page..end_page] {
            page.state = STATE_COMMITTED;
            page.allocation_base = base.0;
            page.protection = 0x04;
            page.kind = TYPE_IMAGE;
        }
        Ok(())
    }

    fn ensure_range_free<E>(&self, address: u32, size: u32) -> Result<(), VmError<E>> {
        let (first, end) = page_range(address, size)?;
        if self.pages[first..end].iter().any(|p| p.state != STATE_FREE) {
            return Err(VmError::AlreadyAllocated);
        }
        Ok(())
    }

    fn ensure_not_free<E>(&self, address: u32, size: u32) -> Result<(), VmError<E>> {
        let (first, end) = page_range(address, size)?;
        if self.pages[first..end].iter().any(|p| p.state == STATE_FREE) {
            return Err(VmError::NotReserved);
        }
        Ok(())
    }

    fn mark_reserved(&mut self, address: u32, size: u32, protection: u8) {
        let (first, end) = page_range::<core::convert::Infallible>(address, size)
            .expect("validated guest VM reservation");
        for page in &mut self.pages[first..end] {
            *page = PageMeta {
                state: STATE_RESERVED,
                protection,
                kind: TYPE_PRIVATE,
                allocation_base: address,
                _padding: 0,
            };
        }
    }

    fn find_free_hint<E>(&mut self, size: u32) -> Result<Option<u32>, VmError<E>> {
        for pass in 0..2 {
            let start = if pass == 0 {
                self.allocation_hint
            } else {
                ALLOC_START
            };
            let mut address = start;
            while let Some(end) = address.checked_add(size) {
                if end > ALLOC_END || end <= address {
                    break;
                }
                if self.ensure_range_free::<E>(address, size).is_ok() {
                    self.allocation_hint =
                        align_up(end, ALLOCATION_GRANULARITY).unwrap_or(ALLOC_END);
                    return Ok(Some(address));
                }
                address = address
                    .checked_add(ALLOCATION_GRANULARITY)
                    .ok_or(VmError::AddressOverflow)?;
            }
        }
        Ok(None)
    }

    fn find_free_top_down<E>(&self, size: u32) -> Result<Option<u32>, VmError<E>> {
        let mut address = align_down(
            ALLOC_END.checked_sub(size).ok_or(VmError::OutOfRange)?,
            ALLOCATION_GRANULARITY,
        );
        loop {
            if address < ALLOC_START {
                break;
            }
            if self.ensure_range_free::<E>(address, size).is_ok() {
                return Ok(Some(address));
            }
            if address < ALLOCATION_GRANULARITY {
                break;
            }
            address -= ALLOCATION_GRANULARITY;
        }
        Ok(None)
    }
}

fn page_range<E>(address: u32, size: u32) -> Result<(usize, usize), VmError<E>> {
    if size == 0 {
        return Err(VmError::OutOfRange);
    }
    let end = address.checked_add(size).ok_or(VmError::AddressOverflow)?;
    let start = (address / GUEST_PAGE_SIZE) as usize;
    let rounded_end = align_up(end, GUEST_PAGE_SIZE).ok_or(VmError::AddressOverflow)?;
    let last = (rounded_end / GUEST_PAGE_SIZE) as usize;
    if last > GUEST_PAGE_COUNT || start >= last {
        return Err(VmError::OutOfRange);
    }
    Ok((start, last))
}

const fn align_down(value: u32, alignment: u32) -> u32 {
    value & !(alignment - 1)
}

fn align_up(value: u32, alignment: u32) -> Option<u32> {
    value
        .checked_add(alignment - 1)
        .map(|v| align_down(v, alignment))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[derive(Default)]
    struct TestBackend {
        commits: Vec<(u32, u32)>,
        zeroes: Vec<(u32, u32)>,
        releases: Vec<(u32, u32)>,
    }

    impl VmBackend for TestBackend {
        type Error = ();

        fn commit(&mut self, address: GuestAddr, size: u32) -> Result<(), Self::Error> {
            self.commits.push((address.0, size));
            Ok(())
        }
        fn zero(&mut self, address: GuestAddr, size: u32) {
            self.zeroes.push((address.0, size));
        }
        fn release_pages(&mut self, address: GuestAddr, size: u32) {
            self.releases.push((address.0, size));
        }
    }

    #[test]
    fn reserves_commits_queries_and_releases_pages() {
        let mut vm = GuestVm::new();
        let mut backend = TestBackend::default();
        let base = vm
            .allocate(
                &mut backend,
                GuestAddr::NULL,
                0x3000,
                MEM_RESERVE | MEM_COMMIT,
                4,
            )
            .unwrap();
        assert_eq!(base, GuestAddr(ALLOC_START));
        assert_eq!(backend.commits, vec![(ALLOC_START, 0x3000)]);
        let region = vm.query(base).unwrap();
        assert_eq!(region.state, VmState::Committed);
        assert_eq!(region.region_size, 0x3000);
        assert_eq!(region.kind, VmType::Private);

        assert!(vm.free(&mut backend, base, 0, MEM_RELEASE).unwrap());
        assert_eq!(backend.releases, vec![(ALLOC_START, 0x3000)]);
        assert_eq!(backend.zeroes.len(), 3);
        assert_eq!(vm.query(base).unwrap().state, VmState::Free);
    }

    #[test]
    fn decommit_recommit_zeroes_pages() {
        let mut vm = GuestVm::new();
        let mut backend = TestBackend::default();
        let base = vm
            .allocate(
                &mut backend,
                GuestAddr::NULL,
                0x2000,
                MEM_RESERVE | MEM_COMMIT,
                4,
            )
            .unwrap();
        vm.free(&mut backend, base, 0x1000, MEM_DECOMMIT).unwrap();
        assert_eq!(vm.query(base).unwrap().state, VmState::Reserved);
        vm.allocate(&mut backend, base, 0x1000, MEM_COMMIT, 4)
            .unwrap();
        assert_eq!(backend.zeroes, vec![(base.0, 0x1000), (base.0, 0x1000)]);
        assert_eq!(vm.query(base).unwrap().state, VmState::Committed);
    }

    #[test]
    fn rejects_overlapping_reservations_and_invalid_release() {
        let mut vm = GuestVm::new();
        let mut backend = TestBackend::default();
        let base = vm
            .allocate(&mut backend, GuestAddr::NULL, 0x1000, MEM_RESERVE, 4)
            .unwrap();
        assert_eq!(
            vm.allocate(&mut backend, base, 0x1000, MEM_RESERVE, 4),
            Err(VmError::AlreadyAllocated)
        );
        assert_eq!(
            vm.free(&mut backend, base, 0x1000, MEM_RELEASE),
            Err(VmError::InvalidReleaseSize)
        );
    }

    #[test]
    fn protect_requires_all_pages_to_be_committed() {
        let mut vm = GuestVm::new();
        let mut backend = TestBackend::default();
        let base = vm
            .allocate(
                &mut backend,
                GuestAddr::NULL,
                0x2000,
                MEM_RESERVE | MEM_COMMIT,
                4,
            )
            .unwrap();
        assert_eq!(vm.protect(base, 0x1000, 0x20).unwrap(), 4);
        assert_eq!(vm.query(base).unwrap().protect, 0x20);
        assert_eq!(vm.protect(GuestAddr(base.0 + 0x1000), 0x1000, 0x20), Ok(4));
    }

    #[test]
    fn top_down_allocations_use_high_addresses() {
        let mut vm = GuestVm::new();
        let mut backend = TestBackend::default();
        let base = vm
            .allocate(
                &mut backend,
                GuestAddr::NULL,
                0x1000,
                MEM_RESERVE | MEM_TOP_DOWN,
                4,
            )
            .unwrap();
        assert!(base.0 > ALLOC_END - 0x100000);
        assert_eq!(base.0 % ALLOCATION_GRANULARITY, 0);
    }
}

// ---------------------------------------------------------------------------
// Optional C ABI bridge. The default Android build remains on the legacy C VM;
// tools/build_android_so.sh can opt into this backend with RUST_VM=1.
use std::sync::{Mutex, OnceLock};

static LIVE_VM: OnceLock<Mutex<GuestVm>> = OnceLock::new();

/// Tracks guest allocations owned by each thread's static TLS vector.
/// The guest allocator remains in C; Rust owns the association and lifecycle.
static TLS_THREADS: OnceLock<Mutex<std::collections::HashMap<u32, (u32, u32)>>> = OnceLock::new();

fn tls_threads() -> &'static Mutex<std::collections::HashMap<u32, (u32, u32)>> {
    TLS_THREADS.get_or_init(|| Mutex::new(std::collections::HashMap::new()))
}

/// Write the TEB's 32-bit static TLS vector pointer through checked guest memory.
///
/// # Safety
/// `guest_mapping` must point to the complete stable writable guest mapping for this call.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_tls_set_teb_array(
    guest_mapping: *mut u8,
    mapped_len: u64,
    teb: u32,
    array: u32,
) -> i32 {
    if guest_mapping.is_null() || teb.checked_add(0x30).is_none() {
        return 0;
    }
    let Ok(mut memory) =
        (unsafe { fc3_runtime_core::GuestMemory::from_raw_parts(guest_mapping, mapped_len) })
    else {
        return 0;
    };
    i32::from(memory.write_u32(GuestAddr(teb + 0x2C), array).is_ok())
}

/// Register a fully initialized TEB static-TLS vector and its backing block.
/// Returns 1 on success, 0 for invalid/duplicate registrations.
#[no_mangle]
pub extern "C" fn fc3_rust_tls_register_thread(teb: u32, block: u32, array: u32) -> i32 {
    if teb == 0 || block == 0 || array == 0 {
        return 0;
    }
    let mut threads = tls_threads()
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    if threads.contains_key(&teb) {
        return 0;
    }
    threads.insert(teb, (block, array));
    1
}

/// Remove a thread's TLS ownership record and return its guest allocations.
/// Returns 1 when found, 0 when no TLS record exists, and -1 for bad outputs.
///
/// # Safety
/// Both output pointers must be writable for one u32 for the duration of the call.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_tls_unregister_thread(
    teb: u32,
    block_out: *mut u32,
    array_out: *mut u32,
) -> i32 {
    if teb == 0 || block_out.is_null() || array_out.is_null() {
        return -1;
    }
    let mut threads = tls_threads()
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    let Some((block, array)) = threads.remove(&teb) else {
        return 0;
    };
    unsafe {
        block_out.write(block);
        array_out.write(array);
    }
    1
}

fn live_vm() -> &'static Mutex<GuestVm> {
    LIVE_VM.get_or_init(|| Mutex::new(GuestVm::new()))
}

struct CBackend;

unsafe extern "C" {
    fn tm_rust_vm_host_commit(address: u32, size: u32) -> i32;
    fn tm_rust_vm_host_zero(address: u32, size: u32);
    fn tm_rust_vm_host_release(address: u32, size: u32);
}

impl VmBackend for CBackend {
    type Error = i32;

    fn commit(&mut self, address: GuestAddr, size: u32) -> Result<(), Self::Error> {
        let result = unsafe { tm_rust_vm_host_commit(address.0, size) };
        if result == 0 {
            Ok(())
        } else {
            Err(result)
        }
    }

    fn zero(&mut self, address: GuestAddr, size: u32) {
        unsafe { tm_rust_vm_host_zero(address.0, size) };
    }

    fn release_pages(&mut self, address: GuestAddr, size: u32) {
        unsafe { tm_rust_vm_host_release(address.0, size) };
    }
}

#[repr(C)]
pub struct Fc3VmMemoryBasicInformation {
    pub base_address: u32,
    pub allocation_base: u32,
    pub allocation_protect: u32,
    pub region_size: u32,
    pub state: u32,
    pub protect: u32,
    pub kind: u32,
}

const _: [(); 28] = [(); core::mem::size_of::<Fc3VmMemoryBasicInformation>()];

#[repr(C)]
pub struct Fc3PeImageInfo {
    pub image_base: u32,
    pub entry_point: u32,
    pub size_of_image: u32,
    pub size_of_headers: u32,
    pub import_rva: u32,
    pub import_size: u32,
    pub resource_rva: u32,
    pub resource_size: u32,
    pub tls_rva: u32,
    pub tls_size: u32,
    pub iat_rva: u32,
    pub iat_size: u32,
    pub section_count: u32,
}

const _: [(); 52] = [(); core::mem::size_of::<Fc3PeImageInfo>()];

/// # Safety
/// If capacity is at least GUEST_PAGE_COUNT, output must point to that many writable bytes.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_vm_copy_committed_pages(
    output: *mut u8,
    capacity: usize,
) -> usize {
    if output.is_null() || capacity < GUEST_PAGE_COUNT {
        return 0;
    }
    let vm = live_vm()
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    for (index, page) in vm.pages.iter().enumerate() {
        unsafe {
            output
                .add(index)
                .write(u8::from(page.state == STATE_COMMITTED));
        }
    }
    GUEST_PAGE_COUNT
}

#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Fc3PeTlsInfo {
    pub directory_rva: u32,
    pub template_start: u32,
    pub template_end: u32,
    pub index_address: u32,
    pub callbacks_address: u32,
    pub zero_fill: u32,
}

/// Enumerate mapped PE32 exports and invoke a C registration callback.
///
/// # Safety
/// image must reference image_len readable bytes and callback must remain valid for this call.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_pe_for_each_export(
    image: *const u8,
    image_len: usize,
    image_base: u32,
    callback: Option<
        extern "C" fn(
            u32,
            *const core::ffi::c_char,
            u32,
            *const core::ffi::c_char,
            *mut core::ffi::c_void,
        ) -> u32,
    >,
    context: *mut core::ffi::c_void,
) -> i32 {
    if image.is_null() || image_len == 0 || image_len > isize::MAX as usize {
        return -1;
    }
    let Some(callback) = callback else {
        return -1;
    };
    let Ok(mapped_size) = u32::try_from(image_len) else {
        return -1;
    };
    if image_base.checked_add(mapped_size).is_none() {
        return -1;
    }
    let exports = {
        let bytes = unsafe { core::slice::from_raw_parts(image, image_len) };
        match fc3_pe_loader::parse_mapped_exports(bytes) {
            Ok(exports) => exports,
            Err(_) => return -1,
        }
    };
    let mut count = 0i32;
    for export in exports {
        let name = match export.name {
            Some(name) => match std::ffi::CString::new(name) {
                Ok(name) => Some(name),
                Err(_) => return -1,
            },
            None => None,
        };
        let forwarder = match export.forwarder {
            Some(forwarder) => match std::ffi::CString::new(forwarder) {
                Ok(value) => Some(value),
                Err(_) => return -1,
            },
            None => None,
        };
        let Some(address) = image_base.checked_add(export.address_rva) else {
            return -1;
        };
        let name_ptr = name
            .as_ref()
            .map_or(core::ptr::null(), |value| value.as_ptr());
        let forwarder_ptr = forwarder
            .as_ref()
            .map_or(core::ptr::null(), |value| value.as_ptr());
        if callback(export.ordinal, name_ptr, address, forwarder_ptr, context) == 0 {
            return -1;
        }
        count = match count.checked_add(1) {
            Some(value) => value,
            None => return -1,
        };
    }
    count
}

/// Initialize a guest TLS block using the shared Rust guest-memory facade.
///
/// # Safety
/// image must reference image_len readable bytes; guest_mapping must be the stable
/// writable base of the complete guest mapping. The caller must serialize guest access.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_pe_initialize_tls_block(
    image: *const u8,
    image_len: usize,
    guest_mapping: *mut u8,
    mapped_len: u64,
    block_address: u32,
) -> i32 {
    if image.is_null()
        || guest_mapping.is_null()
        || image_len == 0
        || image_len > isize::MAX as usize
    {
        return -1;
    }
    let tls = {
        let bytes = unsafe { core::slice::from_raw_parts(image, image_len) };
        match fc3_pe_loader::parse_mapped_tls(bytes) {
            Ok(Some(info)) => info,
            Ok(None) => return 0,
            Err(_) => return -1,
        }
    };
    let Some(template_size) = tls.template_end.checked_sub(tls.template_start) else {
        return -1;
    };
    let Some(total_size) = template_size.checked_add(tls.zero_fill) else {
        return -1;
    };
    if block_address.checked_add(total_size).is_none() {
        return -1;
    }
    let Ok(mut memory) =
        (unsafe { fc3_runtime_core::GuestMemory::from_raw_parts(guest_mapping, mapped_len) })
    else {
        return -1;
    };
    let template = if template_size == 0 {
        Vec::new()
    } else {
        let Ok(bytes) = memory.read_bytes(GuestAddr(tls.template_start), template_size) else {
            return -1;
        };
        bytes.to_vec()
    };
    if memory
        .write_bytes(GuestAddr(block_address), &template)
        .is_err()
        || memory
            .fill(
                GuestAddr(block_address.wrapping_add(template_size)),
                tls.zero_fill,
                0,
            )
            .is_err()
        || (tls.index_address != 0 && memory.write_u32(GuestAddr(tls.index_address), 0).is_err())
    {
        return -1;
    }
    1
}

/// Read and validate TLS metadata from an already-mapped PE32 image.
///
/// # Safety
/// image must reference image_len readable bytes and out must be writable.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_pe_get_tls_info(
    image: *const u8,
    image_len: usize,
    out: *mut Fc3PeTlsInfo,
) -> i32 {
    if image.is_null() || out.is_null() || image_len == 0 || image_len > isize::MAX as usize {
        return -1;
    }
    let bytes = unsafe { core::slice::from_raw_parts(image, image_len) };
    match fc3_pe_loader::parse_mapped_tls(bytes) {
        Ok(Some(info)) => {
            let directory_rva = info.directory_rva;
            unsafe {
                out.write(Fc3PeTlsInfo {
                    directory_rva,
                    template_start: info.template_start,
                    template_end: info.template_end,
                    index_address: info.index_address,
                    callbacks_address: info.callbacks_address,
                    zero_fill: info.zero_fill,
                });
            }
            1
        }
        Ok(None) => {
            unsafe { out.write(Fc3PeTlsInfo::default()) };
            0
        }
        Err(_) => -1,
    }
}

/// Invoke a C callback for each validated TLS callback after dropping the image borrow.
///
/// # Safety
/// image must reference image_len readable bytes and callback must remain valid for this call.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_pe_for_each_tls_callback(
    image: *const u8,
    image_len: usize,
    callback: Option<extern "C" fn(u32, *mut core::ffi::c_void) -> u32>,
    context: *mut core::ffi::c_void,
) -> i32 {
    if image.is_null() || image_len == 0 || image_len > isize::MAX as usize {
        return -1;
    }
    let Some(callback) = callback else {
        return -1;
    };
    let callbacks = {
        let bytes = unsafe { core::slice::from_raw_parts(image, image_len) };
        match fc3_pe_loader::parse_mapped_tls(bytes) {
            Ok(Some(info)) => info.callbacks,
            Ok(None) => Vec::new(),
            Err(_) => return -1,
        }
    };
    let mut invoked = 0i32;
    for callback_va in callbacks {
        if callback(callback_va, context) == 0 {
            return -1;
        }
        invoked = match invoked.checked_add(1) {
            Some(value) => value,
            None => return -1,
        };
    }
    invoked
}

/// Map a PE32 file into a zero-initialized guest image buffer.
///
/// # Safety
/// file must reference file_len readable bytes and mapped must reference mapped_len writable bytes.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_pe_map_image(
    file: *const u8,
    file_len: usize,
    mapped: *mut u8,
    mapped_len: usize,
) -> i32 {
    if file.is_null()
        || mapped.is_null()
        || file_len == 0
        || mapped_len == 0
        || file_len > isize::MAX as usize
        || mapped_len > isize::MAX as usize
    {
        return -1;
    }
    let file_start = file as usize;
    let mapped_start = mapped as usize;
    let Some(file_end) = file_start.checked_add(file_len) else {
        return -1;
    };
    let Some(mapped_end) = mapped_start.checked_add(mapped_len) else {
        return -1;
    };
    if file_start < mapped_end && mapped_start < file_end {
        return -1;
    }
    let source = unsafe { core::slice::from_raw_parts(file, file_len) };
    let destination = unsafe { core::slice::from_raw_parts_mut(mapped, mapped_len) };
    match fc3_pe_loader::map_pe32_image(source, destination) {
        Ok(image) => i32::try_from(image.sections.len()).unwrap_or(-1),
        Err(_) => -1,
    }
}

/// Apply validated PE32 HIGHLOW relocations to a writable mapped image.
///
/// # Safety
/// image must reference image_len writable bytes for the duration of the call.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_pe_apply_relocations(
    image: *mut u8,
    image_len: usize,
    image_base: u32,
    preferred_base: u32,
) -> i32 {
    if image.is_null() || image_len == 0 || image_len > isize::MAX as usize {
        return -1;
    }
    let Ok(mapped_size) = u32::try_from(image_len) else {
        return -1;
    };
    if image_base.checked_add(mapped_size).is_none() {
        return -1;
    }
    let delta = image_base.wrapping_sub(preferred_base);
    let bytes = unsafe { core::slice::from_raw_parts_mut(image, image_len) };
    match fc3_pe_loader::apply_mapped_relocations(bytes, delta) {
        Ok(count) => i32::try_from(count).unwrap_or(-1),
        Err(_) => -1,
    }
}

/// Enumerate import symbols from a mapped PE32 image and invoke a C resolver.
///
/// # Safety
/// image must reference image_len readable bytes; callback must remain valid for this call.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_pe_bind_mapped_imports(
    image: *const u8,
    image_len: usize,
    image_base: u32,
    callback: Option<
        extern "C" fn(
            *const core::ffi::c_char,
            *const core::ffi::c_char,
            u16,
            u32,
            u32,
            *mut core::ffi::c_void,
        ) -> u32,
    >,
    context: *mut core::ffi::c_void,
) -> i32 {
    if image.is_null() || image_len == 0 || image_len > isize::MAX as usize {
        return -1;
    }
    let Some(callback) = callback else {
        return -1;
    };
    let Ok(mapped_size) = u32::try_from(image_len) else {
        return -1;
    };
    if image_base.checked_add(mapped_size).is_none() {
        return -1;
    }
    let bytes = unsafe { core::slice::from_raw_parts(image, image_len) };
    let Ok(modules) = fc3_pe_loader::parse_mapped_imports(bytes) else {
        return -1;
    };
    let mut bound = 0i32;
    for module in modules {
        let Ok(dll) = std::ffi::CString::new(module.name) else {
            return -1;
        };
        for (index, symbol) in module.symbols.into_iter().enumerate() {
            let Ok(index) = u32::try_from(index) else {
                return -1;
            };
            let Some(iat_offset) = index.checked_mul(4) else {
                return -1;
            };
            let Some(iat_rva) = module.first_thunk.checked_add(iat_offset) else {
                return -1;
            };
            let Some(iat_va) = image_base.checked_add(iat_rva) else {
                return -1;
            };
            let (name, ordinal, kind) = match symbol {
                fc3_pe_loader::PeImportSymbol::Name { name, .. } => {
                    let Ok(name) = std::ffi::CString::new(name) else {
                        return -1;
                    };
                    (Some(name), 0, 0)
                }
                fc3_pe_loader::PeImportSymbol::Ordinal(ordinal) => (None, ordinal, 1),
            };
            let name_ptr = name
                .as_ref()
                .map_or(core::ptr::null(), |value| value.as_ptr());
            if callback(dll.as_ptr(), name_ptr, ordinal, kind, iat_va, context) == 0 {
                return -1;
            }
            bound = match bound.checked_add(1) {
                Some(value) => value,
                None => return -1,
            };
        }
    }
    bound
}

/// Validate an on-disk PE32/i386 image and return the fields needed by the C mapper.
///
/// # Safety
/// file must reference file_len readable bytes; output must be null or writable.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_pe_validate(
    file: *const u8,
    file_len: usize,
    output: *mut Fc3PeImageInfo,
) -> i32 {
    if file.is_null() || output.is_null() || file_len == 0 || file_len > isize::MAX as usize {
        return 0;
    }
    let bytes = unsafe { core::slice::from_raw_parts(file, file_len) };
    let Ok(image) = fc3_pe_loader::Pe32Image::parse(bytes) else {
        return 0;
    };
    let import = image.directories[1];
    let resource = image.directories[2];
    let tls = image.directories[9];
    let iat = image.directories[12];
    unsafe {
        output.write(Fc3PeImageInfo {
            image_base: image.image_base.0,
            entry_point: image.entry_point.0,
            size_of_image: image.size_of_image,
            size_of_headers: image.size_of_headers,
            import_rva: import.virtual_address,
            import_size: import.size,
            resource_rva: resource.virtual_address,
            resource_size: resource.size,
            tls_rva: tls.virtual_address,
            tls_size: tls.size,
            iat_rva: iat.virtual_address,
            iat_size: iat.size,
            section_count: image.sections.len() as u32,
        });
    }
    1
}

#[no_mangle]
pub extern "C" fn fc3_rust_vm_alloc(
    address: u32,
    size: u32,
    allocation_type: u32,
    protection: u32,
) -> u32 {
    let mut vm = live_vm()
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    vm.allocate(
        &mut CBackend,
        GuestAddr(address),
        size,
        allocation_type,
        protection,
    )
    .map(|value| value.0)
    .unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn fc3_rust_vm_free(address: u32, size: u32, free_type: u32) -> i32 {
    let mut vm = live_vm()
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    match vm.free(&mut CBackend, GuestAddr(address), size, free_type) {
        Ok(true) => 1,
        Ok(false) | Err(_) => 0,
    }
}

/// # Safety
/// output must be null or point to writable Fc3VmMemoryBasicInformation storage.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_vm_query(
    address: u32,
    output: *mut Fc3VmMemoryBasicInformation,
) -> i32 {
    if output.is_null() {
        return 0;
    }
    let vm = live_vm()
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    let Ok(region) = vm.query(GuestAddr(address)) else {
        return 0;
    };
    let state = match region.state {
        VmState::Free => 0x10000,
        VmState::Reserved => MEM_RESERVE,
        VmState::Committed => MEM_COMMIT,
    };
    let kind = match region.kind {
        VmType::None => 0,
        VmType::Private => 0x20000,
        VmType::Image => 0x1000000,
    };
    unsafe {
        output.write(Fc3VmMemoryBasicInformation {
            base_address: region.base_address.0,
            allocation_base: region.allocation_base.0,
            allocation_protect: region.allocation_protect,
            region_size: region.region_size,
            state,
            protect: region.protect,
            kind,
        });
    }
    1
}

/// # Safety
/// old_protection must be null or point to a writable u32.
#[no_mangle]
pub unsafe extern "C" fn fc3_rust_vm_protect(
    address: u32,
    size: u32,
    protection: u32,
    old_protection: *mut u32,
) -> i32 {
    let mut vm = live_vm()
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    match vm.protect(GuestAddr(address), size, protection) {
        Ok(old) => {
            if !old_protection.is_null() {
                unsafe { old_protection.write(old) };
            }
            1
        }
        Err(_) => 0,
    }
}

#[no_mangle]
pub extern "C" fn fc3_rust_vm_mark_image(address: u32, size: u32) {
    let mut vm = live_vm()
        .lock()
        .unwrap_or_else(|poisoned| poisoned.into_inner());
    let _ = vm.mark_image(GuestAddr(address), size);
}

#[cfg(test)]
mod ffi_tests {
    use super::*;
    use core::mem::MaybeUninit;

    #[no_mangle]
    extern "C" fn tm_rust_vm_host_commit(_address: u32, _size: u32) -> i32 {
        0
    }

    #[no_mangle]
    extern "C" fn tm_rust_vm_host_zero(_address: u32, _size: u32) {}

    #[no_mangle]
    extern "C" fn tm_rust_vm_host_release(_address: u32, _size: u32) {}

    #[test]
    fn ffi_pe_validation_returns_checked_image_metadata() {
        let mut file = vec![0u8; 0x400];
        file[0..2].copy_from_slice(b"MZ");
        file[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
        file[0x80..0x84].copy_from_slice(&0x0000_4550u32.to_le_bytes());
        file[0x84..0x86].copy_from_slice(&0x014cu16.to_le_bytes());
        file[0x86..0x88].copy_from_slice(&1u16.to_le_bytes());
        file[0x94..0x96].copy_from_slice(&0xE0u16.to_le_bytes());
        let opt = 0x98;
        file[opt..opt + 2].copy_from_slice(&0x10Bu16.to_le_bytes());
        file[opt + 16..opt + 20].copy_from_slice(&0x1000u32.to_le_bytes());
        file[opt + 28..opt + 32].copy_from_slice(&0x0040_0000u32.to_le_bytes());
        file[opt + 32..opt + 36].copy_from_slice(&0x1000u32.to_le_bytes());
        file[opt + 36..opt + 40].copy_from_slice(&0x200u32.to_le_bytes());
        file[opt + 56..opt + 60].copy_from_slice(&0x3000u32.to_le_bytes());
        file[opt + 60..opt + 64].copy_from_slice(&0x200u32.to_le_bytes());
        file[opt + 92..opt + 96].copy_from_slice(&16u32.to_le_bytes());
        let section = opt + 0xE0;
        file[section..section + 8].copy_from_slice(b".text\0\0\0");
        file[section + 8..section + 12].copy_from_slice(&0x100u32.to_le_bytes());
        file[section + 12..section + 16].copy_from_slice(&0x1000u32.to_le_bytes());
        file[section + 16..section + 20].copy_from_slice(&0x200u32.to_le_bytes());
        file[section + 20..section + 24].copy_from_slice(&0x200u32.to_le_bytes());

        let mut info = MaybeUninit::<Fc3PeImageInfo>::uninit();
        assert_eq!(
            unsafe { fc3_rust_pe_validate(file.as_ptr(), file.len(), info.as_mut_ptr()) },
            1
        );
        let info = unsafe { info.assume_init() };
        assert_eq!(info.image_base, 0x0040_0000);
        assert_eq!(info.entry_point, 0x0040_1000);
        assert_eq!(info.size_of_image, 0x3000);
        assert_eq!(info.size_of_headers, 0x200);
        assert_eq!(info.section_count, 1);

        let mut invalid_info = MaybeUninit::<Fc3PeImageInfo>::uninit();
        assert_eq!(
            unsafe { fc3_rust_pe_validate(file.as_ptr(), 2, invalid_info.as_mut_ptr()) },
            0
        );
    }

    #[repr(C)]
    #[derive(Default)]
    struct ImportCapture {
        calls: u32,
        first_kind: u32,
        first_iat: u32,
        first_name: [u8; 16],
        second_kind: u32,
        second_ordinal: u16,
        second_iat: u32,
    }

    extern "C" fn capture_import(
        dll: *const core::ffi::c_char,
        name: *const core::ffi::c_char,
        ordinal: u16,
        kind: u32,
        iat_va: u32,
        context: *mut core::ffi::c_void,
    ) -> u32 {
        let capture = unsafe { &mut *context.cast::<ImportCapture>() };
        let dll_name = unsafe { core::ffi::CStr::from_ptr(dll) }.to_bytes();
        if dll_name != b"FC3.dll" {
            return 0;
        }
        if capture.calls == 0 {
            if name.is_null() {
                return 0;
            }
            let import_name = unsafe { core::ffi::CStr::from_ptr(name) }.to_bytes();
            if import_name.len() > capture.first_name.len() {
                return 0;
            }
            capture.first_name[..import_name.len()].copy_from_slice(import_name);
            capture.first_kind = kind;
            capture.first_iat = iat_va;
        } else if capture.calls == 1 {
            if !name.is_null() {
                return 0;
            }
            capture.second_kind = kind;
            capture.second_ordinal = ordinal;
            capture.second_iat = iat_va;
        } else {
            return 0;
        }
        capture.calls += 1;
        1
    }

    extern "C" fn capture_tls_callback(callback: u32, context: *mut core::ffi::c_void) -> u32 {
        let callbacks = unsafe { &mut *context.cast::<Vec<u32>>() };
        callbacks.push(callback);
        1
    }

    #[repr(C)]
    #[derive(Default)]
    struct ExportCapture {
        calls: u32,
        named: u32,
        forwarded: u32,
        last_ordinal: u32,
        last_address: u32,
        last_name: [u8; 16],
    }

    extern "C" fn capture_export(
        ordinal: u32,
        name: *const core::ffi::c_char,
        address: u32,
        forwarder: *const core::ffi::c_char,
        context: *mut core::ffi::c_void,
    ) -> u32 {
        let capture = unsafe { &mut *context.cast::<ExportCapture>() };
        capture.calls += 1;
        capture.last_ordinal = ordinal;
        capture.last_address = address;
        if !name.is_null() {
            let bytes = unsafe { core::ffi::CStr::from_ptr(name) }.to_bytes();
            if bytes.len() > capture.last_name.len() {
                return 0;
            }
            capture.last_name[..bytes.len()].copy_from_slice(bytes);
            capture.named += 1;
        }
        if !forwarder.is_null() {
            let bytes = unsafe { core::ffi::CStr::from_ptr(forwarder) }.to_bytes();
            if bytes != b"OTHER.dll.Func" {
                return 0;
            }
            capture.forwarded += 1;
        }
        1
    }

    #[test]
    fn ffi_tls_block_initializer_copies_template_and_zero_fill() {
        let mut mapping = vec![0xAAu8; 0x10000];
        let image_base = 0x4000usize;
        let image_len = 0x3000usize;
        let image = &mut mapping[image_base..image_base + image_len];
        image[0..2].copy_from_slice(b"MZ");
        image[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
        image[0x80..0x84].copy_from_slice(&0x0000_4550u32.to_le_bytes());
        image[0x84..0x86].copy_from_slice(&0x014cu16.to_le_bytes());
        image[0x86..0x88].copy_from_slice(&1u16.to_le_bytes());
        image[0x94..0x96].copy_from_slice(&0xE0u16.to_le_bytes());
        let opt = 0x98;
        image[opt..opt + 2].copy_from_slice(&0x10Bu16.to_le_bytes());
        image[opt + 28..opt + 32].copy_from_slice(&(image_base as u32).to_le_bytes());
        image[opt + 56..opt + 60].copy_from_slice(&0x3000u32.to_le_bytes());
        image[opt + 92..opt + 96].copy_from_slice(&16u32.to_le_bytes());
        image[opt + 96 + 9 * 8..opt + 96 + 9 * 8 + 4].copy_from_slice(&0x2300u32.to_le_bytes());
        image[opt + 96 + 9 * 8 + 4..opt + 96 + 9 * 8 + 8].copy_from_slice(&24u32.to_le_bytes());
        image[0x2300..0x2304].copy_from_slice(&0x6400u32.to_le_bytes());
        image[0x2304..0x2308].copy_from_slice(&0x6404u32.to_le_bytes());
        image[0x2308..0x230C].copy_from_slice(&0x6500u32.to_le_bytes());
        image[0x230C..0x2310].copy_from_slice(&0u32.to_le_bytes());
        image[0x2310..0x2314].copy_from_slice(&4u32.to_le_bytes());
        image[0x2400..0x2404].copy_from_slice(&[1, 2, 3, 4]);

        let result = unsafe {
            fc3_rust_pe_initialize_tls_block(
                mapping.as_ptr().add(image_base),
                image_len,
                mapping.as_mut_ptr(),
                mapping.len() as u64,
                0x8000,
            )
        };
        assert_eq!(result, 1);
        assert_eq!(&mapping[0x8000..0x8004], &[1, 2, 3, 4]);
        assert_eq!(&mapping[0x8004..0x8008], &[0; 4]);
        assert_eq!(&mapping[0x6500..0x6504], &[0; 4]);
    }

    #[test]
    fn ffi_export_enumerator_preserves_aliases_and_forwarders() {
        let mut image = vec![0u8; 0x3000];
        image[0..2].copy_from_slice(b"MZ");
        image[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
        image[0x80..0x84].copy_from_slice(&0x0000_4550u32.to_le_bytes());
        image[0x84..0x86].copy_from_slice(&0x014cu16.to_le_bytes());
        image[0x86..0x88].copy_from_slice(&1u16.to_le_bytes());
        image[0x94..0x96].copy_from_slice(&0xE0u16.to_le_bytes());
        let opt = 0x98;
        image[opt..opt + 2].copy_from_slice(&0x10Bu16.to_le_bytes());
        image[opt + 56..opt + 60].copy_from_slice(&0x3000u32.to_le_bytes());
        image[opt + 92..opt + 96].copy_from_slice(&16u32.to_le_bytes());
        image[opt + 96..opt + 100].copy_from_slice(&0x2000u32.to_le_bytes());
        image[opt + 100..opt + 104].copy_from_slice(&0x100u32.to_le_bytes());
        image[0x2010..0x2014].copy_from_slice(&10u32.to_le_bytes());
        image[0x2014..0x2018].copy_from_slice(&3u32.to_le_bytes());
        image[0x2018..0x201C].copy_from_slice(&2u32.to_le_bytes());
        image[0x201C..0x2020].copy_from_slice(&0x2080u32.to_le_bytes());
        image[0x2020..0x2024].copy_from_slice(&0x2090u32.to_le_bytes());
        image[0x2024..0x2028].copy_from_slice(&0x20A0u32.to_le_bytes());
        image[0x2080..0x2084].copy_from_slice(&0x1100u32.to_le_bytes());
        image[0x2084..0x2088].copy_from_slice(&0x20B0u32.to_le_bytes());
        image[0x2088..0x208C].copy_from_slice(&0x1200u32.to_le_bytes());
        image[0x2090..0x2094].copy_from_slice(&0x20C0u32.to_le_bytes());
        image[0x2094..0x2098].copy_from_slice(&0x20C8u32.to_le_bytes());
        image[0x20A0..0x20A2].copy_from_slice(&2u16.to_le_bytes());
        image[0x20A2..0x20A4].copy_from_slice(&2u16.to_le_bytes());
        image[0x20B0..0x20BF].copy_from_slice(b"OTHER.dll.Func\0");
        image[0x20C0..0x20C8].copy_from_slice(b"RunGame\0");
        image[0x20C8..0x20CE].copy_from_slice(b"Start\0");

        let mut capture = ExportCapture::default();
        let count = unsafe {
            fc3_rust_pe_for_each_export(
                image.as_ptr(),
                image.len(),
                0x0040_0000,
                Some(capture_export),
                (&mut capture as *mut ExportCapture).cast(),
            )
        };
        assert_eq!(count, 4);
        assert_eq!(capture.calls, 4);
        assert_eq!(capture.named, 2);
        assert_eq!(capture.forwarded, 1);
        assert_eq!(capture.last_ordinal, 12);
        assert_eq!(capture.last_address, 0x0040_1200);
        assert_eq!(&capture.last_name[..5], b"Start");
    }

    #[test]
    fn ffi_tls_metadata_and_callback_iteration_are_bounded() {
        let mut image = vec![0u8; 0x3000];
        image[0..2].copy_from_slice(b"MZ");
        image[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
        image[0x80..0x84].copy_from_slice(&0x0000_4550u32.to_le_bytes());
        image[0x84..0x86].copy_from_slice(&0x014cu16.to_le_bytes());
        image[0x86..0x88].copy_from_slice(&1u16.to_le_bytes());
        image[0x94..0x96].copy_from_slice(&0xE0u16.to_le_bytes());
        let opt = 0x98;
        image[opt..opt + 2].copy_from_slice(&0x10Bu16.to_le_bytes());
        image[opt + 28..opt + 32].copy_from_slice(&0x0040_0000u32.to_le_bytes());
        image[opt + 56..opt + 60].copy_from_slice(&0x3000u32.to_le_bytes());
        image[opt + 92..opt + 96].copy_from_slice(&16u32.to_le_bytes());
        image[opt + 96 + 9 * 8..opt + 96 + 9 * 8 + 4].copy_from_slice(&0x2300u32.to_le_bytes());
        image[opt + 96 + 9 * 8 + 4..opt + 96 + 9 * 8 + 8].copy_from_slice(&24u32.to_le_bytes());
        image[0x2300..0x2304].copy_from_slice(&0x0040_2400u32.to_le_bytes());
        image[0x2304..0x2308].copy_from_slice(&0x0040_2408u32.to_le_bytes());
        image[0x2308..0x230C].copy_from_slice(&0x0040_2500u32.to_le_bytes());
        image[0x230C..0x2310].copy_from_slice(&0x0040_2600u32.to_le_bytes());
        image[0x2310..0x2314].copy_from_slice(&16u32.to_le_bytes());
        image[0x2600..0x2604].copy_from_slice(&0x0040_1100u32.to_le_bytes());
        image[0x2604..0x2608].copy_from_slice(&0x0040_1200u32.to_le_bytes());

        let mut info = Fc3PeTlsInfo::default();
        let status = unsafe { fc3_rust_pe_get_tls_info(image.as_ptr(), image.len(), &mut info) };
        assert_eq!(status, 1);
        assert_eq!(info.directory_rva, 0x2300);
        assert_eq!(info.zero_fill, 16);

        let mut callbacks = Vec::new();
        let count = unsafe {
            fc3_rust_pe_for_each_tls_callback(
                image.as_ptr(),
                image.len(),
                Some(capture_tls_callback),
                (&mut callbacks as *mut Vec<u32>).cast(),
            )
        };
        assert_eq!(count, 2);
        assert_eq!(callbacks, vec![0x0040_1100u32, 0x0040_1200u32]);
    }

    #[test]
    fn ffi_pe_relocation_applies_highlow_fixups() {
        let mut image = vec![0u8; 0x3000];
        image[0..2].copy_from_slice(b"MZ");
        image[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
        image[0x80..0x84].copy_from_slice(&0x0000_4550u32.to_le_bytes());
        image[0x84..0x86].copy_from_slice(&0x014cu16.to_le_bytes());
        image[0x86..0x88].copy_from_slice(&1u16.to_le_bytes());
        image[0x94..0x96].copy_from_slice(&0xE0u16.to_le_bytes());
        let opt = 0x98;
        image[opt..opt + 2].copy_from_slice(&0x10Bu16.to_le_bytes());
        image[opt + 28..opt + 32].copy_from_slice(&0x0040_0000u32.to_le_bytes());
        image[opt + 56..opt + 60].copy_from_slice(&0x3000u32.to_le_bytes());
        image[opt + 92..opt + 96].copy_from_slice(&16u32.to_le_bytes());
        image[opt + 136..opt + 140].copy_from_slice(&0x2200u32.to_le_bytes());
        image[opt + 140..opt + 144].copy_from_slice(&12u32.to_le_bytes());
        image[0x2200..0x2204].copy_from_slice(&0x1000u32.to_le_bytes());
        image[0x2204..0x2208].copy_from_slice(&12u32.to_le_bytes());
        image[0x2208..0x220A].copy_from_slice(&0x3020u16.to_le_bytes());
        image[0x1020..0x1024].copy_from_slice(&0x0040_1234u32.to_le_bytes());

        let applied = unsafe {
            fc3_rust_pe_apply_relocations(image.as_mut_ptr(), image.len(), 0x0050_0000, 0x0040_0000)
        };
        assert_eq!(applied, 1);
        assert_eq!(
            u32::from_le_bytes(image[0x1020..0x1024].try_into().unwrap()),
            0x0050_1234
        );
    }

    #[test]
    fn ffi_mapped_import_enumerator_calls_c_resolver_for_names_and_ordinals() {
        let mut image = vec![0u8; 0x3000];
        image[0..2].copy_from_slice(b"MZ");
        image[0x3c..0x40].copy_from_slice(&0x80u32.to_le_bytes());
        image[0x80..0x84].copy_from_slice(&0x0000_4550u32.to_le_bytes());
        image[0x84..0x86].copy_from_slice(&0x014cu16.to_le_bytes());
        image[0x86..0x88].copy_from_slice(&1u16.to_le_bytes());
        image[0x94..0x96].copy_from_slice(&0xE0u16.to_le_bytes());
        let opt = 0x98;
        image[opt..opt + 2].copy_from_slice(&0x10Bu16.to_le_bytes());
        image[opt + 28..opt + 32].copy_from_slice(&0x0040_0000u32.to_le_bytes());
        image[opt + 56..opt + 60].copy_from_slice(&0x3000u32.to_le_bytes());
        image[opt + 92..opt + 96].copy_from_slice(&16u32.to_le_bytes());
        image[opt + 104..opt + 108].copy_from_slice(&0x2000u32.to_le_bytes());
        image[opt + 108..opt + 112].copy_from_slice(&40u32.to_le_bytes());
        image[0x2000..0x2004].copy_from_slice(&0x2100u32.to_le_bytes());
        image[0x200C..0x2010].copy_from_slice(&0x2080u32.to_le_bytes());
        image[0x2010..0x2014].copy_from_slice(&0x2140u32.to_le_bytes());
        image[0x2080..0x2088].copy_from_slice(b"FC3.dll\0");
        image[0x2100..0x2104].copy_from_slice(&0x2160u32.to_le_bytes());
        image[0x2104..0x2108].copy_from_slice(&0x8000_002Au32.to_le_bytes());
        image[0x2160..0x2162].copy_from_slice(&9u16.to_le_bytes());
        image[0x2162..0x216A].copy_from_slice(b"RunGame\0");

        let mut capture = ImportCapture::default();
        let bound = unsafe {
            fc3_rust_pe_bind_mapped_imports(
                image.as_ptr(),
                image.len(),
                0x0040_0000,
                Some(capture_import),
                (&mut capture as *mut ImportCapture).cast(),
            )
        };
        assert_eq!(bound, 2);
        assert_eq!(capture.calls, 2);
        assert_eq!(capture.first_kind, 0);
        assert_eq!(&capture.first_name[..7], b"RunGame");
        assert_eq!(capture.first_iat, 0x0040_2140);
        assert_eq!(capture.second_kind, 1);
        assert_eq!(capture.second_ordinal, 42);
        assert_eq!(capture.second_iat, 0x0040_2144);
    }

    #[test]
    fn ffi_alloc_query_snapshot_and_release_round_trip() {
        let base = fc3_rust_vm_alloc(0, 0x2000, MEM_RESERVE | MEM_COMMIT, 4);
        assert_eq!(base, ALLOC_START);

        let mut output = MaybeUninit::<Fc3VmMemoryBasicInformation>::uninit();
        assert_eq!(unsafe { fc3_rust_vm_query(base, output.as_mut_ptr()) }, 1);
        let info = unsafe { output.assume_init() };
        assert_eq!(info.base_address, base);
        assert_eq!(info.allocation_base, base);
        assert_eq!(info.region_size, 0x2000);
        assert_eq!(info.state, MEM_COMMIT);
        assert_eq!(info.kind, 0x20000);

        let mut committed = vec![0u8; GUEST_PAGE_COUNT];
        assert_eq!(
            unsafe { fc3_rust_vm_copy_committed_pages(committed.as_mut_ptr(), committed.len()) },
            GUEST_PAGE_COUNT
        );
        assert_eq!(committed[(base / GUEST_PAGE_SIZE) as usize], 1);
        assert_eq!(committed[(base / GUEST_PAGE_SIZE) as usize + 1], 1);

        assert_eq!(fc3_rust_vm_free(base, 0, MEM_RELEASE), 1);
        assert_eq!(
            unsafe { fc3_rust_vm_copy_committed_pages(committed.as_mut_ptr(), committed.len()) },
            GUEST_PAGE_COUNT
        );
        assert_eq!(committed[(base / GUEST_PAGE_SIZE) as usize], 0);
    }

    #[test]
    fn ffi_tls_registry_registers_and_releases_thread_allocations() {
        let teb = 0x7A00_1000;
        let block = 0x7A00_2000;
        let array = 0x7A00_3000;
        assert_eq!(fc3_rust_tls_register_thread(teb, block, array), 1);
        assert_eq!(fc3_rust_tls_register_thread(teb, block, array), 0);

        let mut out_block = 0;
        let mut out_array = 0;
        assert_eq!(
            unsafe { fc3_rust_tls_unregister_thread(teb, &mut out_block, &mut out_array) },
            1
        );
        assert_eq!(out_block, block);
        assert_eq!(out_array, array);
        assert_eq!(
            unsafe { fc3_rust_tls_unregister_thread(teb, &mut out_block, &mut out_array) },
            0
        );
    }

    #[test]
    fn ffi_tls_teb_vector_pointer_uses_checked_guest_memory() {
        let mut storage = [0u8; 64];
        assert_eq!(
            unsafe {
                fc3_rust_tls_set_teb_array(
                    storage.as_mut_ptr(),
                    storage.len() as u64,
                    8,
                    0x1234_5678,
                )
            },
            1
        );
        assert_eq!(
            u32::from_le_bytes(storage[8 + 0x2C..8 + 0x30].try_into().unwrap()),
            0x1234_5678
        );
        assert_eq!(
            unsafe {
                fc3_rust_tls_set_teb_array(storage.as_mut_ptr(), storage.len() as u64, 40, 0)
            },
            0
        );
    }
}
