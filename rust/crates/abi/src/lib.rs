//! Stable ABI primitives shared by the Rust runtime and native platform adapters.
//!
//! Guest pointers are always 32-bit virtual addresses. They must never be cast
//! directly to host pointers: address-space translation belongs to the memory
//! subsystem and must validate the guest range first.
//!

#![deny(unsafe_op_in_unsafe_fn)]

use core::ffi::c_void;

pub const RECOMP_X87_SLOTS: usize = 256;
pub const ICALL_TRACE_SIZE: usize = 128;

/// C-compatible x86 guest register file shared by the native runtime and Rust JIT.
/// Layout mirrors recomp_cpu_t in third_party/pcrecomp/runtime/recomp32/recomp_types.h.
#[repr(C, align(16))]
pub struct RecompCpu {
    pub c_eax: u32,
    pub c_ecx: u32,
    pub c_edx: u32,
    pub c_esp: u32,
    pub c_ebx: u32,
    pub c_esi: u32,
    pub c_edi: u32,
    pub c_ebp: u32,
    /// In Lazy JIT mode: packed x86 EFLAGS (`CF|PF|AF|ZF|SF|DF|OF`).
    pub c_flag_k: u32,
    /// In Lazy JIT mode: x87 FPU status word (`C0..C3`, TOP bits overlaid on read).
    pub c_flag_a: u32,
    pub c_flag_b: u32,
    pub c_flag_cf: u32,
    pub c_cur_func: u32,
    pub c_fs_base: u32,
    pub c_gs_base: u32,
    pub c_mxcsr: u32,
    pub c_icall_trace_idx: u32,
    pub c_icall_count: u32,
    pub c_backedges: u32,
    pub c_fp_sp: i32,
    pub c_fp_top: i32,
    pub c_fpu_cw: u16,
    pub _pad0: u16,
    pub c_mm: [u64; 8],
    pub _pad1: u64,
    pub c_xmm: [[u8; 16]; 8],
    pub c_icall_trace: [u32; ICALL_TRACE_SIZE],
    pub c_icall_from: [u32; ICALL_TRACE_SIZE],
    pub c_host: [*mut c_void; 4],
    pub c_st_win: [f64; RECOMP_X87_SLOTS],
    pub c_st_i64_win: [i64; RECOMP_X87_SLOTS],
}

impl RecompCpu {
    #[inline(always)]
    pub fn gpr(&self, idx: usize) -> u32 {
        match idx {
            0 => self.c_eax,
            1 => self.c_ecx,
            2 => self.c_edx,
            3 => self.c_ebx,
            4 => self.c_esp,
            5 => self.c_ebp,
            6 => self.c_esi,
            7 => self.c_edi,
            _ => 0,
        }
    }

    #[inline(always)]
    pub fn set_gpr(&mut self, idx: usize, val: u32) {
        match idx {
            0 => self.c_eax = val,
            1 => self.c_ecx = val,
            2 => self.c_edx = val,
            3 => self.c_ebx = val,
            4 => self.c_esp = val,
            5 => self.c_ebp = val,
            6 => self.c_esi = val,
            7 => self.c_edi = val,
            _ => {}
        }
    }

    #[inline(always)]
    pub fn fp_ensure_window(&mut self) {
        if self.c_fp_sp <= 8 || self.c_fp_sp > (RECOMP_X87_SLOTS as i32 - 9) {
            let from = self.c_fp_sp.clamp(0, RECOMP_X87_SLOTS as i32 - 8) as usize;
            let to = (((RECOMP_X87_SLOTS as i32 / 2 - 4) & !7) | (self.c_fp_sp & 7)) as usize;
            self.c_st_win.copy_within(from..from + 8, to);
            self.c_st_i64_win.copy_within(from..from + 8, to);
            self.c_fp_sp = to as i32;
        }
    }

    #[inline(always)]
    pub fn fp_push(&mut self, val: f64) {
        self.fp_ensure_window();
        self.c_fp_sp -= 1;
        let sp = self.c_fp_sp as usize;
        self.c_st_win[sp] = val;
        self.c_st_i64_win[sp] = 0;
        self.c_fp_top = (RECOMP_X87_SLOTS as i32 / 2) - self.c_fp_sp;
    }

    #[inline(always)]
    pub fn fp_push_i64(&mut self, val: f64, raw: i64) {
        self.fp_ensure_window();
        self.c_fp_sp -= 1;
        let sp = self.c_fp_sp as usize;
        self.c_st_win[sp] = val;
        self.c_st_i64_win[sp] = raw;
        self.c_fp_top = (RECOMP_X87_SLOTS as i32 / 2) - self.c_fp_sp;
    }

    #[inline(always)]
    pub fn fp_pop(&mut self) -> f64 {
        let sp = self.c_fp_sp as usize;
        let v = self.c_st_win[sp];
        self.c_fp_sp += 1;
        self.fp_ensure_window();
        self.c_fp_top = (RECOMP_X87_SLOTS as i32 / 2) - self.c_fp_sp;
        v
    }

    #[inline(always)]
    pub fn st(&self, i: usize) -> f64 {
        self.c_st_win[(self.c_fp_sp as usize).wrapping_add(i) & (RECOMP_X87_SLOTS - 1)]
    }

    #[inline(always)]
    pub fn set_st(&mut self, i: usize, v: f64) {
        let idx = (self.c_fp_sp as usize).wrapping_add(i) & (RECOMP_X87_SLOTS - 1);
        self.c_st_win[idx] = v;
        self.c_st_i64_win[idx] = 0;
    }

    #[inline(always)]
    pub fn st_i64(&self, i: usize) -> i64 {
        self.c_st_i64_win[(self.c_fp_sp as usize).wrapping_add(i) & (RECOMP_X87_SLOTS - 1)]
    }
}

const _: () = {
    assert!(core::mem::size_of::<RecompCpu>() == 5440);
    assert!(core::mem::align_of::<RecompCpu>() == 16);
    assert!(core::mem::offset_of!(RecompCpu, c_eax) == 0);
    assert!(core::mem::offset_of!(RecompCpu, c_esp) == 12);
    assert!(core::mem::offset_of!(RecompCpu, c_cur_func) == 48);
    assert!(core::mem::offset_of!(RecompCpu, c_xmm) == 160);
    assert!(core::mem::offset_of!(RecompCpu, c_host) == 1312);
    assert!(core::mem::offset_of!(RecompCpu, c_st_win) == 1344);
    assert!(core::mem::offset_of!(RecompCpu, c_st_i64_win) == 3392);
};

/// A 32-bit virtual address in the emulated x86 process.
#[repr(transparent)]
#[derive(Clone, Copy, Debug, Default, Eq, Hash, Ord, PartialEq, PartialOrd)]
pub struct GuestAddr(pub u32);

impl GuestAddr {
    pub const NULL: Self = Self(0);
    pub const NULL_GUARD_END: u32 = 0x0001_0000;
    pub const ALLOC_START: u32 = 0x0200_0000;
    pub const ALLOC_END: u32 = 0xF000_0000;
    pub const SHIM_START: u32 = 0xFFE0_0000;

    #[inline]
    pub const fn is_null(self) -> bool {
        self.0 == 0
    }

    #[inline]
    pub const fn checked_add(self, bytes: u32) -> Option<Self> {
        match self.0.checked_add(bytes) {
            Some(value) => Some(Self(value)),
            None => None,
        }
    }

    #[inline]
    pub const fn checked_range(self, len: u32) -> Option<GuestRange> {
        if len == 0 {
            return None;
        }
        match self.0.checked_add(len) {
            Some(end) => Some(GuestRange {
                start: self,
                end: Self(end),
            }),
            None => None,
        }
    }
}

/// Half-open guest virtual-address range [start, end).
#[repr(C)]
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct GuestRange {
    pub start: GuestAddr,
    pub end: GuestAddr,
}

impl GuestRange {
    #[inline]
    pub const fn len(self) -> u32 {
        self.end.0.saturating_sub(self.start.0)
    }

    #[inline]
    pub const fn is_empty(self) -> bool {
        self.start.0 >= self.end.0
    }

    #[inline]
    pub const fn contains(self, addr: GuestAddr) -> bool {
        addr.0 >= self.start.0 && addr.0 < self.end.0
    }

    #[inline]
    pub const fn contains_range(self, other: Self) -> bool {
        other.start.0 >= self.start.0 && other.end.0 <= self.end.0
    }
}

/// Internal runtime statuses, translated to Win32 errors at the ABI boundary.
#[repr(i32)]
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum RuntimeStatus {
    Ok = 0,
    InvalidArgument = -1,
    OutOfBounds = -2,
    NotFound = -3,
    NotSupported = -4,
    OutOfMemory = -5,
    Internal = -6,
}

/// x86 shim stack view: [return address][arg0][arg1]... .
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub struct GuestCallFrame {
    pub stack: GuestAddr,
    pub argument_count: u32,
}

impl GuestCallFrame {
    pub const RETURN_ADDRESS_BYTES: u32 = 4;
    pub const ARGUMENT_BYTES: u32 = 4;

    pub const fn argument_address(self, index: u32) -> Option<GuestAddr> {
        if index >= self.argument_count {
            return None;
        }
        let arg_offset = match index.checked_mul(Self::ARGUMENT_BYTES) {
            Some(value) => value,
            None => return None,
        };
        let stack_offset = match arg_offset.checked_add(Self::RETURN_ADDRESS_BYTES) {
            Some(value) => value,
            None => return None,
        };
        self.stack.checked_add(stack_offset)
    }

    pub const fn stdcall_pop_bytes(self) -> Option<u32> {
        match self.argument_count.checked_mul(Self::ARGUMENT_BYTES) {
            Some(args) => args.checked_add(Self::RETURN_ADDRESS_BYTES),
            None => None,
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn guest_address_addition_never_wraps() {
        assert_eq!(GuestAddr(0x1000).checked_add(0x20), Some(GuestAddr(0x1020)));
        assert_eq!(GuestAddr(u32::MAX - 1).checked_add(2), None);
    }

    #[test]
    fn guest_ranges_are_half_open_and_checked() {
        let range = GuestAddr(0x1000).checked_range(0x100).unwrap();
        assert_eq!(range.len(), 0x100);
        assert!(range.contains(GuestAddr(0x1000)));
        assert!(range.contains(GuestAddr(0x10FF)));
        assert!(!range.contains(GuestAddr(0x1100)));
        assert!(GuestAddr(u32::MAX - 2).checked_range(8).is_none());
        assert!(GuestAddr(0x1000).checked_range(0).is_none());
    }

    #[test]
    fn call_frame_uses_x86_dword_arguments() {
        let frame = GuestCallFrame {
            stack: GuestAddr(0x8000),
            argument_count: 3,
        };
        assert_eq!(frame.argument_address(0), Some(GuestAddr(0x8004)));
        assert_eq!(frame.argument_address(2), Some(GuestAddr(0x800C)));
        assert_eq!(frame.argument_address(3), None);
        assert_eq!(frame.stdcall_pop_bytes(), Some(16));
    }

    #[test]
    fn call_frame_detects_stack_overflow() {
        let frame = GuestCallFrame {
            stack: GuestAddr(u32::MAX - 2),
            argument_count: 1,
        };
        assert_eq!(frame.argument_address(0), None);
        assert_eq!(frame.stdcall_pop_bytes(), Some(8));
    }

    #[test]
    fn status_values_are_stable() {
        assert_eq!(RuntimeStatus::Ok as i32, 0);
        assert_eq!(RuntimeStatus::OutOfBounds as i32, -2);
    }

    #[test]
    fn jit_cpu_layout_matches_existing_contract() {
        assert_eq!(core::mem::size_of::<RecompCpu>(), 5440);
        assert_eq!(core::mem::align_of::<RecompCpu>(), 16);
        assert_eq!(core::mem::offset_of!(RecompCpu, c_eax), 0);
        assert_eq!(core::mem::offset_of!(RecompCpu, c_esp), 12);
        assert_eq!(core::mem::offset_of!(RecompCpu, c_cur_func), 48);
        assert_eq!(core::mem::offset_of!(RecompCpu, c_xmm), 160);
        assert_eq!(core::mem::offset_of!(RecompCpu, c_st_win), 1344);
        assert_eq!(core::mem::offset_of!(RecompCpu, c_st_i64_win), 3392);
    }
}
