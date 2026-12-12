//! Rust runtime core, introduced behind the existing C ABI.
//!
//! This crate deliberately starts with guest-memory access. The legacy runtime
//! continues to own the active process mapping until integration tests establish
//! parity. The adapter can then construct GuestMemory over that mapping.

#![deny(unsafe_op_in_unsafe_fn)]

use core::marker::PhantomData;
use core::ptr::NonNull;

pub use fc3_abi::{GuestAddr, GuestRange, RuntimeStatus};

/// A checked view over the host mapping that backs the 32-bit guest address space.
///
/// The exclusive lifetime prevents Rust code from creating overlapping mutable
/// views through this API. The C runtime must not concurrently mutate the same
/// memory while this view is used unless access is externally synchronized.
pub struct GuestMemory<'a> {
    base: NonNull<u8>,
    mapped_len: u64,
    _exclusive: PhantomData<&'a mut [u8]>,
}

impl<'a> GuestMemory<'a> {
    /// Create a view over an existing guest mapping.
    ///
    /// # Safety
    /// - base must point to at least mapped_len writable bytes.
    /// - the mapping must remain allocated and at the same address for 'a.
    /// - caller must ensure no unsynchronized native/guest access races with this view.
    /// - mapped_len must not exceed the 4 GiB guest address-space size.
    pub unsafe fn from_raw_parts(base: *mut u8, mapped_len: u64) -> Result<Self, MemoryError> {
        if mapped_len == 0 || mapped_len > (u32::MAX as u64) + 1 {
            return Err(MemoryError::InvalidMappingLength);
        }
        let base = NonNull::new(base).ok_or(MemoryError::NullBase)?;
        Ok(Self {
            base,
            mapped_len,
            _exclusive: PhantomData,
        })
    }

    #[inline]
    pub const fn mapped_len(&self) -> u64 {
        self.mapped_len
    }

    #[inline]
    pub fn validate(&self, addr: GuestAddr, len: u32) -> Result<GuestRange, MemoryError> {
        let range = addr
            .checked_range(len)
            .ok_or(MemoryError::AddressOverflow)?;
        if range.end.0 as u64 > self.mapped_len {
            return Err(MemoryError::OutOfBounds);
        }
        Ok(range)
    }

    #[inline]
    fn checked_ptr(&self, addr: GuestAddr, len: u32) -> Result<*mut u8, MemoryError> {
        self.validate(addr, len)?;
        Ok(unsafe { self.base.as_ptr().add(addr.0 as usize) })
    }

    pub fn read_u8(&self, addr: GuestAddr) -> Result<u8, MemoryError> {
        let ptr = self.checked_ptr(addr, 1)?;
        Ok(unsafe { ptr.read() })
    }

    pub fn read_u16(&self, addr: GuestAddr) -> Result<u16, MemoryError> {
        let ptr = self.checked_ptr(addr, 2)?;
        let bytes = unsafe { core::slice::from_raw_parts(ptr, 2) };
        Ok(u16::from_le_bytes([bytes[0], bytes[1]]))
    }

    pub fn read_u32(&self, addr: GuestAddr) -> Result<u32, MemoryError> {
        let ptr = self.checked_ptr(addr, 4)?;
        let bytes = unsafe { core::slice::from_raw_parts(ptr, 4) };
        Ok(u32::from_le_bytes([bytes[0], bytes[1], bytes[2], bytes[3]]))
    }

    pub fn read_u64(&self, addr: GuestAddr) -> Result<u64, MemoryError> {
        let ptr = self.checked_ptr(addr, 8)?;
        let bytes = unsafe { core::slice::from_raw_parts(ptr, 8) };
        Ok(u64::from_le_bytes([
            bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5], bytes[6], bytes[7],
        ]))
    }

    pub fn write_u8(&mut self, addr: GuestAddr, value: u8) -> Result<(), MemoryError> {
        let ptr = self.checked_ptr(addr, 1)?;
        unsafe { ptr.write(value) };
        Ok(())
    }

    pub fn write_u16(&mut self, addr: GuestAddr, value: u16) -> Result<(), MemoryError> {
        let ptr = self.checked_ptr(addr, 2)?;
        unsafe { core::ptr::copy_nonoverlapping(value.to_le_bytes().as_ptr(), ptr, 2) };
        Ok(())
    }

    pub fn write_u32(&mut self, addr: GuestAddr, value: u32) -> Result<(), MemoryError> {
        let ptr = self.checked_ptr(addr, 4)?;
        unsafe { core::ptr::copy_nonoverlapping(value.to_le_bytes().as_ptr(), ptr, 4) };
        Ok(())
    }

    pub fn write_u64(&mut self, addr: GuestAddr, value: u64) -> Result<(), MemoryError> {
        let ptr = self.checked_ptr(addr, 8)?;
        unsafe { core::ptr::copy_nonoverlapping(value.to_le_bytes().as_ptr(), ptr, 8) };
        Ok(())
    }

    pub fn read_bytes(&self, addr: GuestAddr, len: u32) -> Result<&[u8], MemoryError> {
        if len == 0 {
            return Ok(&[]);
        }
        let ptr = self.checked_ptr(addr, len)?;
        Ok(unsafe { core::slice::from_raw_parts(ptr, len as usize) })
    }

    pub fn write_bytes(&mut self, addr: GuestAddr, data: &[u8]) -> Result<(), MemoryError> {
        if data.is_empty() {
            return Ok(());
        }
        let len = u32::try_from(data.len()).map_err(|_| MemoryError::AddressOverflow)?;
        let ptr = self.checked_ptr(addr, len)?;
        unsafe { core::ptr::copy_nonoverlapping(data.as_ptr(), ptr, data.len()) };
        Ok(())
    }

    pub fn fill(&mut self, addr: GuestAddr, len: u32, value: u8) -> Result<(), MemoryError> {
        if len == 0 {
            return Ok(());
        }
        let ptr = self.checked_ptr(addr, len)?;
        unsafe { core::ptr::write_bytes(ptr, value, len as usize) };
        Ok(())
    }
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum MemoryError {
    NullBase,
    InvalidMappingLength,
    AddressOverflow,
    OutOfBounds,
}

impl core::fmt::Display for MemoryError {
    fn fmt(&self, f: &mut core::fmt::Formatter<'_>) -> core::fmt::Result {
        match self {
            Self::NullBase => f.write_str("guest mapping base is null"),
            Self::InvalidMappingLength => f.write_str("guest mapping length is invalid"),
            Self::AddressOverflow => {
                f.write_str("guest address range overflows 32-bit address space")
            }
            Self::OutOfBounds => f.write_str("guest address range is outside mapped memory"),
        }
    }
}

impl std::error::Error for MemoryError {}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn little_endian_scalar_access_round_trips() {
        let mut storage = [0u8; 64];
        let mut mem = unsafe {
            GuestMemory::from_raw_parts(storage.as_mut_ptr(), storage.len() as u64).unwrap()
        };
        mem.write_u8(GuestAddr(1), 0xAB).unwrap();
        mem.write_u16(GuestAddr(2), 0x1234).unwrap();
        mem.write_u32(GuestAddr(4), 0x1234_5678).unwrap();
        mem.write_u64(GuestAddr(8), 0x0123_4567_89AB_CDEF).unwrap();

        assert_eq!(mem.read_u8(GuestAddr(1)).unwrap(), 0xAB);
        assert_eq!(mem.read_u16(GuestAddr(2)).unwrap(), 0x1234);
        assert_eq!(mem.read_u32(GuestAddr(4)).unwrap(), 0x1234_5678);
        assert_eq!(mem.read_u64(GuestAddr(8)).unwrap(), 0x0123_4567_89AB_CDEF);
    }

    #[test]
    fn byte_ranges_and_fill_are_checked() {
        let mut storage = [0u8; 16];
        let mut mem = unsafe {
            GuestMemory::from_raw_parts(storage.as_mut_ptr(), storage.len() as u64).unwrap()
        };
        mem.write_bytes(GuestAddr(4), &[1, 2, 3, 4]).unwrap();
        assert_eq!(mem.read_bytes(GuestAddr(4), 4).unwrap(), &[1, 2, 3, 4]);
        mem.fill(GuestAddr(6), 2, 0xFF).unwrap();
        assert_eq!(
            mem.read_bytes(GuestAddr(4), 4).unwrap(),
            &[1, 2, 0xFF, 0xFF]
        );
    }

    #[test]
    fn empty_byte_operations_are_noops() {
        let mut storage = [0x5Au8; 8];
        let mut mem = unsafe {
            GuestMemory::from_raw_parts(storage.as_mut_ptr(), storage.len() as u64).unwrap()
        };
        assert_eq!(mem.read_bytes(GuestAddr(8), 0).unwrap(), &[]);
        mem.write_bytes(GuestAddr(u32::MAX), &[]).unwrap();
        mem.fill(GuestAddr(u32::MAX), 0, 0xFF).unwrap();
        assert_eq!(storage, [0x5A; 8]);
    }

    #[test]
    fn rejects_out_of_bounds_and_wrapping_ranges() {
        let mut storage = [0u8; 16];
        let mem = unsafe {
            GuestMemory::from_raw_parts(storage.as_mut_ptr(), storage.len() as u64).unwrap()
        };
        assert_eq!(mem.read_u32(GuestAddr(14)), Err(MemoryError::OutOfBounds));
        assert_eq!(
            mem.validate(GuestAddr(u32::MAX - 1), 4),
            Err(MemoryError::AddressOverflow)
        );
        assert_eq!(
            mem.validate(GuestAddr(1), 0),
            Err(MemoryError::AddressOverflow)
        );
    }

    #[test]
    fn rejects_invalid_mapping() {
        assert_eq!(
            unsafe { GuestMemory::from_raw_parts(core::ptr::null_mut(), 16) }.err(),
            Some(MemoryError::NullBase)
        );
        let mut storage = [0u8; 1];
        assert_eq!(
            unsafe { GuestMemory::from_raw_parts(storage.as_mut_ptr(), 0) }.err(),
            Some(MemoryError::InvalidMappingLength)
        );
    }
}
