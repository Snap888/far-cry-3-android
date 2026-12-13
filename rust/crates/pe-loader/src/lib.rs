//! Bounds-checked PE32/i386 image inspection for the Rust runtime.
//!
//! This crate parses the on-disk image only. Mapping, relocations, imports and
//! TLS remain owned by the legacy loader until parity tests cover each stage.

#![deny(unsafe_op_in_unsafe_fn)]

use fc3_abi::GuestAddr;
use std::fmt;

const DOS_MAGIC: &[u8; 2] = b"MZ";
const PE_MAGIC: u32 = 0x0000_4550;
const IMAGE_FILE_MACHINE_I386: u16 = 0x014c;
const PE32_OPTIONAL_MAGIC: u16 = 0x010b;
const DOS_E_LFANEW_OFFSET: usize = 0x3c;
const COFF_HEADER_SIZE: usize = 20;
const SECTION_HEADER_SIZE: usize = 40;
const PE32_DATA_DIRECTORY_OFFSET: usize = 96;
const MAX_DATA_DIRECTORIES: usize = 16;

#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub struct DataDirectory {
    pub virtual_address: u32,
    pub size: u32,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PeSection {
    pub name: [u8; 8],
    pub virtual_size: u32,
    pub virtual_address: u32,
    pub raw_size: u32,
    pub raw_offset: u32,
    pub characteristics: u32,
}

/// Copy PE headers and raw-backed section bytes into a zero-initialized image buffer.
/// The caller must zero the destination before calling this function.
pub fn map_pe32_image(file: &[u8], mapped: &mut [u8]) -> Result<Pe32Image, PeError> {
    let image = Pe32Image::parse(file)?;
    if mapped.len() < image.size_of_image as usize {
        return Err(PeError::InvalidImageLayout);
    }
    let image_size = image.size_of_image as usize;
    mapped[..image_size].fill(0);
    let headers = image.size_of_headers as usize;
    mapped[..headers].copy_from_slice(&file[..headers]);
    for section in &image.sections {
        let copy_size = if section.virtual_size == 0 {
            section.raw_size
        } else {
            section.raw_size.min(section.virtual_size)
        };
        let raw_start = section.raw_offset as usize;
        let raw_end = raw_start
            .checked_add(copy_size as usize)
            .ok_or(PeError::IntegerOverflow)?;
        let image_start = section.virtual_address as usize;
        let image_end = image_start
            .checked_add(copy_size as usize)
            .ok_or(PeError::IntegerOverflow)?;
        let source = file
            .get(raw_start..raw_end)
            .ok_or(PeError::RvaNotFileBacked(section.virtual_address))?;
        let destination = mapped
            .get_mut(image_start..image_end)
            .ok_or(PeError::InvalidImageLayout)?;
        destination.copy_from_slice(source);
    }
    Ok(image)
}

impl PeSection {
    pub fn display_name(&self) -> String {
        let end = self.name.iter().position(|&b| b == 0).unwrap_or(8);
        String::from_utf8_lossy(&self.name[..end]).into_owned()
    }

    pub fn mapped_size(&self) -> u32 {
        self.virtual_size.max(self.raw_size)
    }
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Pe32Image {
    pub image_base: GuestAddr,
    pub entry_point: GuestAddr,
    pub size_of_image: u32,
    pub size_of_headers: u32,
    pub section_alignment: u32,
    pub file_alignment: u32,
    pub sections: Vec<PeSection>,
    pub directories: [DataDirectory; MAX_DATA_DIRECTORIES],
}

impl Pe32Image {
    pub fn parse(file: &[u8]) -> Result<Self, PeError> {
        if file.len() < 0x40 {
            return Err(PeError::Truncated("DOS header"));
        }
        if &file[..2] != DOS_MAGIC {
            return Err(PeError::InvalidDosSignature);
        }
        let pe_offset = read_u32(file, DOS_E_LFANEW_OFFSET)? as usize;
        let coff_offset = pe_offset.checked_add(4).ok_or(PeError::IntegerOverflow)?;
        let optional_offset = coff_offset
            .checked_add(COFF_HEADER_SIZE)
            .ok_or(PeError::IntegerOverflow)?;
        let coff_end = coff_offset
            .checked_add(COFF_HEADER_SIZE)
            .ok_or(PeError::IntegerOverflow)?;
        if file.get(pe_offset..coff_end).is_none() {
            return Err(PeError::Truncated("PE/COFF header"));
        }
        if read_u32(file, pe_offset)? != PE_MAGIC {
            return Err(PeError::InvalidPeSignature);
        }

        let machine = read_u16(file, coff_offset)?;
        if machine != IMAGE_FILE_MACHINE_I386 {
            return Err(PeError::UnsupportedMachine(machine));
        }
        let section_count = read_u16(file, coff_offset + 2)? as usize;
        let optional_size = read_u16(file, coff_offset + 16)? as usize;
        if section_count == 0 || section_count > 96 {
            return Err(PeError::InvalidSectionCount(section_count));
        }
        let optional_end = optional_offset
            .checked_add(optional_size)
            .ok_or(PeError::IntegerOverflow)?;
        if file.get(optional_offset..optional_end).is_none() {
            return Err(PeError::Truncated("optional header"));
        }
        if optional_size < PE32_DATA_DIRECTORY_OFFSET {
            return Err(PeError::Truncated("PE32 optional header"));
        }
        if read_u16(file, optional_offset)? != PE32_OPTIONAL_MAGIC {
            return Err(PeError::UnsupportedOptionalHeader);
        }

        let entry_rva = read_u32(file, optional_offset + 16)?;
        let image_base = read_u32(file, optional_offset + 28)?;
        let section_alignment = read_u32(file, optional_offset + 32)?;
        let file_alignment = read_u32(file, optional_offset + 36)?;
        let size_of_image = read_u32(file, optional_offset + 56)?;
        let size_of_headers = read_u32(file, optional_offset + 60)?;
        if image_base == 0
            || size_of_image == 0
            || size_of_headers == 0
            || size_of_headers as usize > file.len()
        {
            return Err(PeError::InvalidImageLayout);
        }
        if section_alignment == 0 || file_alignment == 0 {
            return Err(PeError::InvalidAlignment);
        }
        let entry_point = image_base
            .checked_add(entry_rva)
            .ok_or(PeError::IntegerOverflow)?;
        let image_end = image_base
            .checked_add(size_of_image)
            .ok_or(PeError::IntegerOverflow)?;
        if entry_rva >= size_of_image || image_end <= image_base {
            return Err(PeError::InvalidEntryPoint);
        }

        let directory_count_offset = optional_offset + PE32_DATA_DIRECTORY_OFFSET - 4;
        let directory_count = read_u32(file, directory_count_offset)? as usize;
        let available_directories = optional_size.saturating_sub(PE32_DATA_DIRECTORY_OFFSET) / 8;
        let count = directory_count
            .min(available_directories)
            .min(MAX_DATA_DIRECTORIES);
        let mut directories = [DataDirectory::default(); MAX_DATA_DIRECTORIES];
        for (i, directory) in directories.iter_mut().take(count).enumerate() {
            let offset = optional_offset + PE32_DATA_DIRECTORY_OFFSET + i * 8;
            directory.virtual_address = read_u32(file, offset)?;
            directory.size = read_u32(file, offset + 4)?;
            if directory.virtual_address != 0 {
                let end = directory
                    .virtual_address
                    .checked_add(directory.size)
                    .ok_or(PeError::IntegerOverflow)?;
                if i == 4 {
                    // IMAGE_DIRECTORY_ENTRY_SECURITY is a file offset, not an RVA.
                    if end as usize > file.len() {
                        return Err(PeError::DirectoryOutOfFile(i));
                    }
                } else if end > size_of_image {
                    return Err(PeError::DirectoryOutOfImage(i));
                }
            }
        }

        let section_table = optional_end;
        let section_table_size = section_count
            .checked_mul(SECTION_HEADER_SIZE)
            .ok_or(PeError::IntegerOverflow)?;
        let section_table_end = section_table
            .checked_add(section_table_size)
            .ok_or(PeError::IntegerOverflow)?;
        if file.get(section_table..section_table_end).is_none()
            || section_table_end > size_of_headers as usize
        {
            return Err(PeError::Truncated("section table"));
        }

        let mut sections = Vec::with_capacity(section_count);
        for i in 0..section_count {
            let off = section_table + i * SECTION_HEADER_SIZE;
            let mut name = [0u8; 8];
            name.copy_from_slice(&file[off..off + 8]);
            let virtual_size = read_u32(file, off + 8)?;
            let virtual_address = read_u32(file, off + 12)?;
            let raw_size = read_u32(file, off + 16)?;
            let raw_offset = read_u32(file, off + 20)?;
            let characteristics = read_u32(file, off + 36)?;
            let mapped_size = virtual_size.max(raw_size);
            let virtual_end = virtual_address
                .checked_add(mapped_size)
                .ok_or(PeError::IntegerOverflow)?;
            let raw_end = raw_offset
                .checked_add(raw_size)
                .ok_or(PeError::IntegerOverflow)?;
            if virtual_end > size_of_image || (raw_size != 0 && raw_end as usize > file.len()) {
                return Err(PeError::InvalidSectionRange(i));
            }
            sections.push(PeSection {
                name,
                virtual_size,
                virtual_address,
                raw_size,
                raw_offset,
                characteristics,
            });
        }

        Ok(Self {
            image_base: GuestAddr(image_base),
            entry_point: GuestAddr(entry_point),
            size_of_image,
            size_of_headers,
            section_alignment,
            file_alignment,
            sections,
            directories,
        })
    }

    /// Resolve an RVA to file bytes. Virtual zero-fill tails are intentionally
    /// not represented as file data and return None.
    pub fn file_offset_for_rva(&self, rva: u32, len: u32) -> Option<usize> {
        let end = rva.checked_add(len)?;
        if end <= self.size_of_headers {
            let file_end = end as usize;
            return (file_end <= self.size_of_headers as usize).then_some(rva as usize);
        }
        for section in &self.sections {
            let raw_va_end = section.virtual_address.checked_add(section.raw_size)?;
            if rva >= section.virtual_address && end <= raw_va_end {
                let delta = rva.checked_sub(section.virtual_address)?;
                let offset = section.raw_offset.checked_add(delta)?;
                let file_end = offset.checked_add(len)?;
                return (file_end <= section.raw_offset + section.raw_size)
                    .then_some(offset as usize);
            }
        }
        None
    }

    pub fn read_c_string_rva<'a>(
        &self,
        file: &'a [u8],
        rva: u32,
        max_len: usize,
    ) -> Result<&'a [u8], PeError> {
        let offset = self
            .file_offset_for_rva(rva, 1)
            .ok_or(PeError::RvaNotFileBacked(rva))?;
        let available = file.len().saturating_sub(offset).min(max_len);
        let bytes = &file[offset..offset + available];
        let end = bytes
            .iter()
            .position(|&b| b == 0)
            .ok_or(PeError::UnterminatedString(rva))?;
        Ok(&bytes[..end])
    }

    /// Parse the import descriptor table and PE32 thunk arrays. The walk is
    /// bounded by the directory, image and file; it never maps or mutates data.
    pub fn parse_imports(&self, file: &[u8]) -> Result<Vec<PeImportModule>, PeError> {
        const IMPORT_DIRECTORY_INDEX: usize = 1;
        const IMPORT_DESCRIPTOR_SIZE: u32 = 20;
        const MAX_IMPORT_DESCRIPTORS: u32 = 4096;
        const MAX_THUNKS_PER_MODULE: u32 = 65_536;
        const ORDINAL_FLAG32: u32 = 0x8000_0000;

        let directory = self.directories[IMPORT_DIRECTORY_INDEX];
        if directory.virtual_address == 0 || directory.size == 0 {
            return Ok(Vec::new());
        }
        if directory.size < IMPORT_DESCRIPTOR_SIZE {
            return Err(PeError::InvalidImportDirectory);
        }
        let descriptor_count =
            (directory.size / IMPORT_DESCRIPTOR_SIZE).min(MAX_IMPORT_DESCRIPTORS);
        let mut modules = Vec::new();
        let mut terminated = false;

        for index in 0..descriptor_count {
            let descriptor_rva = directory
                .virtual_address
                .checked_add(
                    index
                        .checked_mul(IMPORT_DESCRIPTOR_SIZE)
                        .ok_or(PeError::IntegerOverflow)?,
                )
                .ok_or(PeError::IntegerOverflow)?;
            let original_first_thunk = self.read_rva_u32(file, descriptor_rva)?;
            let timestamp = self.read_rva_u32(file, descriptor_rva + 4)?;
            let forwarder_chain = self.read_rva_u32(file, descriptor_rva + 8)?;
            let name_rva = self.read_rva_u32(file, descriptor_rva + 12)?;
            let first_thunk = self.read_rva_u32(file, descriptor_rva + 16)?;

            if original_first_thunk == 0
                && timestamp == 0
                && forwarder_chain == 0
                && name_rva == 0
                && first_thunk == 0
            {
                terminated = true;
                break;
            }
            if name_rva == 0 || first_thunk == 0 {
                return Err(PeError::InvalidImportDirectory);
            }

            let module_name = self.read_c_string_rva(file, name_rva, 260)?.to_vec();
            let thunk_rva = if original_first_thunk != 0 {
                original_first_thunk
            } else {
                first_thunk
            };
            let mut symbols = Vec::new();
            let mut thunk_terminated = false;

            for thunk_index in 0..MAX_THUNKS_PER_MODULE {
                let entry_rva = thunk_rva
                    .checked_add(thunk_index.checked_mul(4).ok_or(PeError::IntegerOverflow)?)
                    .ok_or(PeError::IntegerOverflow)?;
                let value = self.read_rva_u32(file, entry_rva)?;
                if value == 0 {
                    thunk_terminated = true;
                    break;
                }
                if value & ORDINAL_FLAG32 != 0 {
                    symbols.push(PeImportSymbol::Ordinal((value & 0xffff) as u16));
                } else {
                    let hint_name_rva = value & !ORDINAL_FLAG32;
                    let hint = self.read_rva_u16(file, hint_name_rva)?;
                    let name_rva = hint_name_rva
                        .checked_add(2)
                        .ok_or(PeError::IntegerOverflow)?;
                    let name = self.read_c_string_rva(file, name_rva, 4096)?.to_vec();
                    symbols.push(PeImportSymbol::Name { hint, name });
                }
            }
            if !thunk_terminated {
                return Err(PeError::UnterminatedThunkTable(thunk_rva));
            }

            modules.push(PeImportModule {
                name: module_name,
                original_first_thunk,
                timestamp,
                forwarder_chain,
                first_thunk,
                symbols,
            });
        }

        if !terminated {
            return Err(PeError::UnterminatedImportDescriptors);
        }
        Ok(modules)
    }

    fn read_rva_u16(&self, file: &[u8], rva: u32) -> Result<u16, PeError> {
        let offset = self
            .file_offset_for_rva(rva, 2)
            .ok_or(PeError::RvaNotFileBacked(rva))?;
        read_u16(file, offset)
    }

    fn read_rva_u32(&self, file: &[u8], rva: u32) -> Result<u32, PeError> {
        let offset = self
            .file_offset_for_rva(rva, 4)
            .ok_or(PeError::RvaNotFileBacked(rva))?;
        read_u32(file, offset)
    }
}

/// Parse import descriptors from an already-mapped PE32 image.
///
/// Unlike `Pe32Image::parse_imports`, all directory and thunk addresses are RVAs
/// into the mapped image, so raw-file section translation is not performed.
pub fn parse_mapped_imports(image: &[u8]) -> Result<Vec<PeImportModule>, PeError> {
    const IMPORT_DIRECTORY_INDEX: usize = 1;
    const IMPORT_DESCRIPTOR_SIZE: u32 = 20;
    const MAX_IMPORT_DESCRIPTORS: u32 = 4096;
    const MAX_THUNKS_PER_MODULE: u32 = 65_536;
    const ORDINAL_FLAG32: u32 = 0x8000_0000;

    if image.len() < 0x40 || &image[..2] != DOS_MAGIC {
        return Err(PeError::InvalidDosSignature);
    }
    let pe_offset = read_u32(image, DOS_E_LFANEW_OFFSET)? as usize;
    let coff = pe_offset.checked_add(4).ok_or(PeError::IntegerOverflow)?;
    if read_u32(image, pe_offset)? != PE_MAGIC {
        return Err(PeError::InvalidPeSignature);
    }
    if read_u16(image, coff)? != IMAGE_FILE_MACHINE_I386 {
        return Err(PeError::UnsupportedMachine(read_u16(image, coff)?));
    }
    let optional_size = read_u16(image, coff + 16)? as usize;
    let optional = coff
        .checked_add(COFF_HEADER_SIZE)
        .ok_or(PeError::IntegerOverflow)?;
    if optional_size < PE32_DATA_DIRECTORY_OFFSET + 16
        || image
            .get(
                optional
                    ..optional
                        .checked_add(optional_size)
                        .ok_or(PeError::IntegerOverflow)?,
            )
            .is_none()
        || read_u16(image, optional)? != PE32_OPTIONAL_MAGIC
    {
        return Err(PeError::Truncated("mapped PE32 optional header"));
    }
    let size_of_image = read_u32(image, optional + 56)?;
    if size_of_image == 0 || size_of_image as usize > image.len() {
        return Err(PeError::InvalidImageLayout);
    }
    let directory_count = read_u32(image, optional + PE32_DATA_DIRECTORY_OFFSET - 4)? as usize;
    if directory_count <= IMPORT_DIRECTORY_INDEX {
        return Ok(Vec::new());
    }
    let import_rva = read_u32(
        image,
        optional + PE32_DATA_DIRECTORY_OFFSET + IMPORT_DIRECTORY_INDEX * 8,
    )?;
    let import_size = read_u32(
        image,
        optional + PE32_DATA_DIRECTORY_OFFSET + IMPORT_DIRECTORY_INDEX * 8 + 4,
    )?;
    if import_rva == 0 || import_size == 0 {
        return Ok(Vec::new());
    }
    let import_end = import_rva
        .checked_add(import_size)
        .ok_or(PeError::IntegerOverflow)?;
    if import_end > size_of_image {
        return Err(PeError::DirectoryOutOfImage(IMPORT_DIRECTORY_INDEX));
    }
    if import_size < IMPORT_DESCRIPTOR_SIZE {
        return Err(PeError::InvalidImportDirectory);
    }

    let descriptor_count = (import_size / IMPORT_DESCRIPTOR_SIZE).min(MAX_IMPORT_DESCRIPTORS);
    let mut modules = Vec::new();
    let mut terminated = false;
    for index in 0..descriptor_count {
        let descriptor = import_rva
            .checked_add(
                index
                    .checked_mul(IMPORT_DESCRIPTOR_SIZE)
                    .ok_or(PeError::IntegerOverflow)?,
            )
            .ok_or(PeError::IntegerOverflow)?;
        let original_first_thunk = mapped_u32(image, size_of_image, descriptor)?;
        let timestamp = mapped_u32(image, size_of_image, descriptor + 4)?;
        let forwarder_chain = mapped_u32(image, size_of_image, descriptor + 8)?;
        let name_rva = mapped_u32(image, size_of_image, descriptor + 12)?;
        let first_thunk = mapped_u32(image, size_of_image, descriptor + 16)?;
        if original_first_thunk == 0
            && timestamp == 0
            && forwarder_chain == 0
            && name_rva == 0
            && first_thunk == 0
        {
            terminated = true;
            break;
        }
        if name_rva == 0 || first_thunk == 0 {
            return Err(PeError::InvalidImportDirectory);
        }
        let module_name = mapped_c_string(image, size_of_image, name_rva, 260)?.to_vec();
        let thunk_rva = if original_first_thunk != 0 {
            original_first_thunk
        } else {
            first_thunk
        };
        let mut symbols = Vec::new();
        let mut thunk_terminated = false;
        for thunk_index in 0..MAX_THUNKS_PER_MODULE {
            let entry_rva = thunk_rva
                .checked_add(thunk_index.checked_mul(4).ok_or(PeError::IntegerOverflow)?)
                .ok_or(PeError::IntegerOverflow)?;
            let value = mapped_u32(image, size_of_image, entry_rva)?;
            if value == 0 {
                thunk_terminated = true;
                break;
            }
            if value & ORDINAL_FLAG32 != 0 {
                symbols.push(PeImportSymbol::Ordinal((value & 0xffff) as u16));
            } else {
                let hint = mapped_u16(image, size_of_image, value)?;
                let name_rva = value.checked_add(2).ok_or(PeError::IntegerOverflow)?;
                let name = mapped_c_string(image, size_of_image, name_rva, 4096)?.to_vec();
                symbols.push(PeImportSymbol::Name { hint, name });
            }
            first_thunk
                .checked_add(
                    (thunk_index + 1)
                        .checked_mul(4)
                        .ok_or(PeError::IntegerOverflow)?,
                )
                .filter(|&end| end <= size_of_image)
                .ok_or(PeError::InvalidImportDirectory)?;
        }
        if !thunk_terminated {
            return Err(PeError::UnterminatedThunkTable(thunk_rva));
        }
        modules.push(PeImportModule {
            name: module_name,
            original_first_thunk,
            timestamp,
            forwarder_chain,
            first_thunk,
            symbols,
        });
    }
    if !terminated {
        return Err(PeError::UnterminatedImportDescriptors);
    }
    Ok(modules)
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PeTlsInfo {
    pub directory_rva: u32,
    pub template_start: u32,
    pub template_end: u32,
    pub index_address: u32,
    pub callbacks_address: u32,
    pub zero_fill: u32,
    pub callbacks: Vec<u32>,
}

/// Parse the PE32 TLS directory and its bounded callback array from a mapped image.
pub fn parse_mapped_tls(image: &[u8]) -> Result<Option<PeTlsInfo>, PeError> {
    const TLS_DIRECTORY_INDEX: usize = 9;
    const TLS_DIRECTORY_SIZE: u32 = 24;
    const MAX_TLS_CALLBACKS: u32 = 256;

    if image.len() < 0x40 || &image[..2] != DOS_MAGIC {
        return Err(PeError::InvalidDosSignature);
    }
    let pe_offset = read_u32(image, DOS_E_LFANEW_OFFSET)? as usize;
    let coff = pe_offset.checked_add(4).ok_or(PeError::IntegerOverflow)?;
    if read_u32(image, pe_offset)? != PE_MAGIC {
        return Err(PeError::InvalidPeSignature);
    }
    if read_u16(image, coff)? != IMAGE_FILE_MACHINE_I386 {
        return Err(PeError::UnsupportedMachine(read_u16(image, coff)?));
    }
    let optional_size = read_u16(image, coff + 16)? as usize;
    let optional = coff
        .checked_add(COFF_HEADER_SIZE)
        .ok_or(PeError::IntegerOverflow)?;
    if optional_size < PE32_DATA_DIRECTORY_OFFSET + (TLS_DIRECTORY_INDEX + 1) * 8
        || image
            .get(
                optional
                    ..optional
                        .checked_add(optional_size)
                        .ok_or(PeError::IntegerOverflow)?,
            )
            .is_none()
        || read_u16(image, optional)? != PE32_OPTIONAL_MAGIC
    {
        return Err(PeError::Truncated("mapped PE32 TLS header"));
    }
    let image_base = read_u32(image, optional + 28)?;
    let size_of_image = read_u32(image, optional + 56)?;
    if size_of_image == 0 || size_of_image as usize > image.len() {
        return Err(PeError::InvalidImageLayout);
    }
    let directory_count = read_u32(image, optional + PE32_DATA_DIRECTORY_OFFSET - 4)? as usize;
    if directory_count <= TLS_DIRECTORY_INDEX {
        return Ok(None);
    }
    let directory = optional + PE32_DATA_DIRECTORY_OFFSET + TLS_DIRECTORY_INDEX * 8;
    let tls_rva = read_u32(image, directory)?;
    let tls_size = read_u32(image, directory + 4)?;
    if tls_rva == 0 && tls_size == 0 {
        return Ok(None);
    }
    if tls_rva == 0 || tls_size < TLS_DIRECTORY_SIZE {
        return Err(PeError::InvalidTlsDirectory);
    }
    let tls_end = tls_rva
        .checked_add(TLS_DIRECTORY_SIZE)
        .ok_or(PeError::IntegerOverflow)?;
    if tls_end > size_of_image {
        return Err(PeError::InvalidTlsDirectory);
    }
    let template_start = read_u32(image, tls_rva as usize)?;
    let template_end = read_u32(image, tls_rva as usize + 4)?;
    let index_address = read_u32(image, tls_rva as usize + 8)?;
    let callbacks_address = read_u32(image, tls_rva as usize + 12)?;
    let zero_fill = read_u32(image, tls_rva as usize + 16)?;
    let image_end = image_base
        .checked_add(size_of_image)
        .ok_or(PeError::IntegerOverflow)?;

    if (template_start == 0) != (template_end == 0)
        || (template_start != 0
            && (template_start < image_base
                || template_end < template_start
                || template_end > image_end))
        || (index_address != 0
            && (index_address < image_base
                || index_address
                    .checked_add(4)
                    .is_none_or(|end| end > image_end)))
        || (callbacks_address != 0
            && (callbacks_address < image_base || callbacks_address >= image_end))
    {
        return Err(PeError::InvalidTlsDirectory);
    }

    let mut callbacks = Vec::new();
    if callbacks_address != 0 {
        let callbacks_rva = callbacks_address - image_base;
        let mut terminated = false;
        for index in 0..=MAX_TLS_CALLBACKS {
            let entry_rva = callbacks_rva
                .checked_add(index.checked_mul(4).ok_or(PeError::IntegerOverflow)?)
                .ok_or(PeError::IntegerOverflow)?;
            let callback = mapped_u32(image, size_of_image, entry_rva)?;
            if callback == 0 {
                terminated = true;
                break;
            }
            if index == MAX_TLS_CALLBACKS {
                return Err(PeError::UnterminatedTlsCallbacks);
            }
            if callback < image_base || callback >= image_end {
                return Err(PeError::InvalidTlsDirectory);
            }
            callbacks.push(callback);
        }
        if !terminated {
            return Err(PeError::UnterminatedTlsCallbacks);
        }
    }
    Ok(Some(PeTlsInfo {
        directory_rva: tls_rva,
        template_start,
        template_end,
        index_address,
        callbacks_address,
        zero_fill,
        callbacks,
    }))
}

/// Apply PE32 HIGHLOW base relocations to an already-mapped image.
pub fn apply_mapped_relocations(image: &mut [u8], delta: u32) -> Result<usize, PeError> {
    const RELOCATION_DIRECTORY_INDEX: usize = 5;
    const RELOCATION_BLOCK_HEADER_SIZE: u32 = 8;
    const IMAGE_REL_BASED_ABSOLUTE: u16 = 0;
    const IMAGE_REL_BASED_HIGHLOW: u16 = 3;

    if image.len() < 0x40 || &image[..2] != DOS_MAGIC {
        return Err(PeError::InvalidDosSignature);
    }
    let pe_offset = read_u32(image, DOS_E_LFANEW_OFFSET)? as usize;
    let coff = pe_offset.checked_add(4).ok_or(PeError::IntegerOverflow)?;
    if read_u32(image, pe_offset)? != PE_MAGIC {
        return Err(PeError::InvalidPeSignature);
    }
    if read_u16(image, coff)? != IMAGE_FILE_MACHINE_I386 {
        return Err(PeError::UnsupportedMachine(read_u16(image, coff)?));
    }
    let optional_size = read_u16(image, coff + 16)? as usize;
    let optional = coff
        .checked_add(COFF_HEADER_SIZE)
        .ok_or(PeError::IntegerOverflow)?;
    if optional_size < PE32_DATA_DIRECTORY_OFFSET + (RELOCATION_DIRECTORY_INDEX + 1) * 8
        || image
            .get(
                optional
                    ..optional
                        .checked_add(optional_size)
                        .ok_or(PeError::IntegerOverflow)?,
            )
            .is_none()
        || read_u16(image, optional)? != PE32_OPTIONAL_MAGIC
    {
        return Err(PeError::Truncated("mapped PE32 relocation header"));
    }
    let size_of_image = read_u32(image, optional + 56)?;
    if size_of_image == 0 || size_of_image as usize > image.len() {
        return Err(PeError::InvalidImageLayout);
    }
    if delta == 0 {
        return Ok(0);
    }
    let directory_count = read_u32(image, optional + PE32_DATA_DIRECTORY_OFFSET - 4)? as usize;
    if directory_count <= RELOCATION_DIRECTORY_INDEX {
        return Err(PeError::InvalidRelocationDirectory);
    }
    let directory = optional + PE32_DATA_DIRECTORY_OFFSET + RELOCATION_DIRECTORY_INDEX * 8;
    let reloc_rva = read_u32(image, directory)?;
    let reloc_size = read_u32(image, directory + 4)?;
    if reloc_rva == 0 || reloc_size < RELOCATION_BLOCK_HEADER_SIZE {
        return Err(PeError::InvalidRelocationDirectory);
    }
    let reloc_end = reloc_rva
        .checked_add(reloc_size)
        .ok_or(PeError::IntegerOverflow)?;
    if reloc_end > size_of_image || reloc_end as usize > image.len() {
        return Err(PeError::DirectoryOutOfImage(RELOCATION_DIRECTORY_INDEX));
    }

    let mut cursor = reloc_rva;
    let mut applied = 0usize;
    while cursor < reloc_end {
        if reloc_end - cursor < RELOCATION_BLOCK_HEADER_SIZE {
            return Err(PeError::InvalidRelocationDirectory);
        }
        let page_rva = read_u32(image, cursor as usize)?;
        let block_size = read_u32(image, cursor as usize + 4)?;
        if page_rva & 0xFFF != 0 || block_size < RELOCATION_BLOCK_HEADER_SIZE || block_size & 1 != 0
        {
            return Err(PeError::InvalidRelocationDirectory);
        }
        let block_end = cursor
            .checked_add(block_size)
            .ok_or(PeError::IntegerOverflow)?;
        if block_end > reloc_end {
            return Err(PeError::InvalidRelocationDirectory);
        }
        let mut entry_rva = cursor + RELOCATION_BLOCK_HEADER_SIZE;
        while entry_rva < block_end {
            let entry = read_u16(image, entry_rva as usize)?;
            let kind = entry >> 12;
            let offset = (entry & 0x0FFF) as u32;
            if kind == IMAGE_REL_BASED_HIGHLOW {
                let target = page_rva
                    .checked_add(offset)
                    .ok_or(PeError::IntegerOverflow)?;
                let target_end = target.checked_add(4).ok_or(PeError::IntegerOverflow)?;
                if target_end > size_of_image || target_end as usize > image.len() {
                    return Err(PeError::InvalidRelocationDirectory);
                }
                let old = read_u32(image, target as usize)?;
                image[target as usize..target_end as usize]
                    .copy_from_slice(&old.wrapping_add(delta).to_le_bytes());
                applied += 1;
            } else if kind != IMAGE_REL_BASED_ABSOLUTE {
                return Err(PeError::UnsupportedRelocationType(kind));
            }
            entry_rva += 2;
        }
        cursor = block_end;
    }
    Ok(applied)
}

fn mapped_u16(image: &[u8], image_size: u32, rva: u32) -> Result<u16, PeError> {
    let end = rva.checked_add(2).ok_or(PeError::IntegerOverflow)?;
    if end > image_size {
        return Err(PeError::RvaNotFileBacked(rva));
    }
    read_u16(image, rva as usize)
}

fn mapped_u32(image: &[u8], image_size: u32, rva: u32) -> Result<u32, PeError> {
    let end = rva.checked_add(4).ok_or(PeError::IntegerOverflow)?;
    if end > image_size {
        return Err(PeError::RvaNotFileBacked(rva));
    }
    read_u32(image, rva as usize)
}

fn mapped_c_string(
    image: &[u8],
    image_size: u32,
    rva: u32,
    max_len: usize,
) -> Result<&[u8], PeError> {
    if rva >= image_size {
        return Err(PeError::RvaNotFileBacked(rva));
    }
    let available = (image_size - rva) as usize;
    let bytes = &image[rva as usize..rva as usize + available.min(max_len)];
    let end = bytes
        .iter()
        .position(|&byte| byte == 0)
        .ok_or(PeError::UnterminatedString(rva))?;
    Ok(&bytes[..end])
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub enum PeImportSymbol {
    Name { hint: u16, name: Vec<u8> },
    Ordinal(u16),
}

/// A parsed PE export forwarder target. The DLL portion is normalized only
/// structurally; callers decide how module names are matched and loaded.
#[derive(Clone, Debug, Eq, PartialEq)]
pub enum PeForwarderTarget {
    Name { dll: Vec<u8>, symbol: Vec<u8> },
    Ordinal { dll: Vec<u8>, ordinal: u16 },
}

/// Parse the PE forwarder grammar "DLL.Symbol" or "DLL.#ordinal".
/// Split at the final dot so names such as "OTHER.dll.Func" retain ".dll".
pub fn parse_export_forwarder(value: &[u8]) -> Result<PeForwarderTarget, PeForwarderError> {
    if value.is_empty() || value.contains(&0) {
        return Err(PeForwarderError::Invalid);
    }
    let split = value
        .iter()
        .rposition(|&byte| byte == b'.')
        .ok_or(PeForwarderError::Invalid)?;
    let dll = &value[..split];
    let symbol = &value[split + 1..];
    if dll.is_empty() || symbol.is_empty() || !dll.is_ascii() || !symbol.is_ascii() {
        return Err(PeForwarderError::Invalid);
    }
    if symbol[0] == b'#' {
        if symbol.len() == 1 || !symbol[1..].iter().all(u8::is_ascii_digit) {
            return Err(PeForwarderError::Invalid);
        }
        let mut ordinal: u32 = 0;
        for digit in &symbol[1..] {
            ordinal = ordinal
                .checked_mul(10)
                .and_then(|n| n.checked_add((digit - b'0') as u32))
                .ok_or(PeForwarderError::OrdinalOutOfRange)?;
        }
        if ordinal == 0 || ordinal > u16::MAX as u32 {
            return Err(PeForwarderError::OrdinalOutOfRange);
        }
        return Ok(PeForwarderTarget::Ordinal {
            dll: dll.to_vec(),
            ordinal: ordinal as u16,
        });
    }
    if symbol.iter().any(|byte| byte.is_ascii_whitespace()) {
        return Err(PeForwarderError::Invalid);
    }
    Ok(PeForwarderTarget::Name {
        dll: dll.to_vec(),
        symbol: symbol.to_vec(),
    })
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PeForwarderError {
    Invalid,
    OrdinalOutOfRange,
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PeExportSymbol {
    pub ordinal: u32,
    pub name: Option<Vec<u8>>,
    pub address_rva: u32,
    pub forwarder: Option<Vec<u8>>,
}

/// Enumerate named and ordinal PE32 exports from a mapped image.
pub fn parse_mapped_exports(image: &[u8]) -> Result<Vec<PeExportSymbol>, PeError> {
    const EXPORT_DIRECTORY_INDEX: usize = 0;
    const EXPORT_DIRECTORY_SIZE: u32 = 40;
    const MAX_EXPORT_FUNCTIONS: u32 = 65_536;
    const MAX_EXPORT_NAMES: u32 = 65_536;

    if image.len() < 0x40 || &image[..2] != DOS_MAGIC {
        return Err(PeError::InvalidDosSignature);
    }
    let pe_offset = read_u32(image, DOS_E_LFANEW_OFFSET)? as usize;
    let coff = pe_offset.checked_add(4).ok_or(PeError::IntegerOverflow)?;
    if read_u32(image, pe_offset)? != PE_MAGIC {
        return Err(PeError::InvalidPeSignature);
    }
    if read_u16(image, coff)? != IMAGE_FILE_MACHINE_I386 {
        return Err(PeError::UnsupportedMachine(read_u16(image, coff)?));
    }
    let optional_size = read_u16(image, coff + 16)? as usize;
    let optional = coff
        .checked_add(COFF_HEADER_SIZE)
        .ok_or(PeError::IntegerOverflow)?;
    if optional_size < PE32_DATA_DIRECTORY_OFFSET + 8
        || image
            .get(
                optional
                    ..optional
                        .checked_add(optional_size)
                        .ok_or(PeError::IntegerOverflow)?,
            )
            .is_none()
        || read_u16(image, optional)? != PE32_OPTIONAL_MAGIC
    {
        return Err(PeError::Truncated("mapped PE32 export header"));
    }
    let size_of_image = read_u32(image, optional + 56)?;
    if size_of_image == 0 || size_of_image as usize > image.len() {
        return Err(PeError::InvalidImageLayout);
    }
    let directory_count = read_u32(image, optional + PE32_DATA_DIRECTORY_OFFSET - 4)? as usize;
    if directory_count == 0 {
        return Ok(Vec::new());
    }
    let export_rva = read_u32(image, optional + PE32_DATA_DIRECTORY_OFFSET)?;
    let export_size = read_u32(image, optional + PE32_DATA_DIRECTORY_OFFSET + 4)?;
    if export_rva == 0 && export_size == 0 {
        return Ok(Vec::new());
    }
    if export_rva == 0 || export_size < EXPORT_DIRECTORY_SIZE {
        return Err(PeError::InvalidExportDirectory);
    }
    let export_end = export_rva
        .checked_add(export_size)
        .ok_or(PeError::IntegerOverflow)?;
    if export_end > size_of_image {
        return Err(PeError::DirectoryOutOfImage(EXPORT_DIRECTORY_INDEX));
    }
    let base_ordinal = mapped_u32(image, size_of_image, export_rva + 16)?;
    let function_count = mapped_u32(image, size_of_image, export_rva + 20)?;
    let name_count = mapped_u32(image, size_of_image, export_rva + 24)?;
    let functions_rva = mapped_u32(image, size_of_image, export_rva + 28)?;
    let names_rva = mapped_u32(image, size_of_image, export_rva + 32)?;
    let ordinals_rva = mapped_u32(image, size_of_image, export_rva + 36)?;
    if function_count > MAX_EXPORT_FUNCTIONS || name_count > MAX_EXPORT_NAMES {
        return Err(PeError::InvalidExportDirectory);
    }
    let table_range = |rva: u32, count: u32, stride: u32| -> Result<(), PeError> {
        let bytes = count.checked_mul(stride).ok_or(PeError::IntegerOverflow)?;
        let end = rva.checked_add(bytes).ok_or(PeError::IntegerOverflow)?;
        if end > size_of_image {
            return Err(PeError::InvalidExportDirectory);
        }
        Ok(())
    };
    table_range(functions_rva, function_count, 4)?;
    table_range(names_rva, name_count, 4)?;
    table_range(ordinals_rva, name_count, 2)?;

    if (function_count != 0 && functions_rva == 0)
        || (name_count != 0 && (names_rva == 0 || ordinals_rva == 0))
    {
        return Err(PeError::InvalidExportDirectory);
    }
    let mut names = vec![Vec::<Vec<u8>>::new(); function_count as usize];
    for index in 0..name_count {
        let name_rva = mapped_u32(image, size_of_image, names_rva + index * 4)?;
        let function_index = mapped_u16(image, size_of_image, ordinals_rva + index * 2)? as u32;
        if function_index >= function_count {
            return Err(PeError::InvalidExportDirectory);
        }
        names[function_index as usize]
            .push(mapped_c_string(image, size_of_image, name_rva, 4096)?.to_vec());
    }

    let mut exports = Vec::new();
    for index in 0..function_count {
        let address_rva = mapped_u32(image, size_of_image, functions_rva + index * 4)?;
        if address_rva == 0 {
            continue;
        }
        let ordinal = base_ordinal
            .checked_add(index)
            .ok_or(PeError::IntegerOverflow)?;
        if ordinal > u16::MAX as u32 {
            return Err(PeError::InvalidExportDirectory);
        }
        let forwarder = if address_rva >= export_rva && address_rva < export_end {
            let remaining = (export_end - address_rva) as usize;
            let forwarder =
                mapped_c_string(image, size_of_image, address_rva, remaining.min(4096))?;
            Some(forwarder.to_vec())
        } else {
            if address_rva >= size_of_image {
                return Err(PeError::InvalidExportDirectory);
            }
            None
        };
        let mut aliases = std::mem::take(&mut names[index as usize]);
        if aliases.is_empty() {
            exports.push(PeExportSymbol {
                ordinal,
                name: None,
                address_rva,
                forwarder,
            });
        } else {
            for name in aliases.drain(..) {
                exports.push(PeExportSymbol {
                    ordinal,
                    name: Some(name),
                    address_rva,
                    forwarder: forwarder.clone(),
                });
            }
        }
    }
    Ok(exports)
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PeImportModule {
    pub name: Vec<u8>,
    pub original_first_thunk: u32,
    pub timestamp: u32,
    pub forwarder_chain: u32,
    pub first_thunk: u32,
    pub symbols: Vec<PeImportSymbol>,
}

fn read_u16(bytes: &[u8], offset: usize) -> Result<u16, PeError> {
    let b = bytes
        .get(offset..offset.checked_add(2).ok_or(PeError::IntegerOverflow)?)
        .ok_or(PeError::Truncated("integer"))?;
    Ok(u16::from_le_bytes([b[0], b[1]]))
}

fn read_u32(bytes: &[u8], offset: usize) -> Result<u32, PeError> {
    let b = bytes
        .get(offset..offset.checked_add(4).ok_or(PeError::IntegerOverflow)?)
        .ok_or(PeError::Truncated("integer"))?;
    Ok(u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
}

#[derive(Clone, Debug, Eq, PartialEq)]
pub enum PeError {
    Truncated(&'static str),
    InvalidDosSignature,
    InvalidPeSignature,
    UnsupportedMachine(u16),
    UnsupportedOptionalHeader,
    InvalidSectionCount(usize),
    InvalidImageLayout,
    InvalidAlignment,
    InvalidEntryPoint,
    IntegerOverflow,
    DirectoryOutOfImage(usize),
    DirectoryOutOfFile(usize),
    InvalidImportDirectory,
    InvalidRelocationDirectory,
    InvalidTlsDirectory,
    InvalidExportDirectory,
    UnterminatedTlsCallbacks,
    UnsupportedRelocationType(u16),
    UnterminatedImportDescriptors,
    UnterminatedThunkTable(u32),
    InvalidSectionRange(usize),
    RvaNotFileBacked(u32),
    UnterminatedString(u32),
}

impl fmt::Display for PeError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        write!(f, "{self:?}")
    }
}
impl std::error::Error for PeError {}

#[cfg(test)]
mod tests {
    use super::*;

    fn put16(b: &mut [u8], o: usize, v: u16) {
        b[o..o + 2].copy_from_slice(&v.to_le_bytes());
    }
    fn put32(b: &mut [u8], o: usize, v: u32) {
        b[o..o + 4].copy_from_slice(&v.to_le_bytes());
    }

    fn fixture() -> Vec<u8> {
        let mut b = vec![0u8; 0x400];
        b[0..2].copy_from_slice(b"MZ");
        put32(&mut b, 0x3c, 0x80);
        put32(&mut b, 0x80, PE_MAGIC);
        put16(&mut b, 0x84, IMAGE_FILE_MACHINE_I386);
        put16(&mut b, 0x86, 1);
        put16(&mut b, 0x94, 0xE0);
        let opt = 0x98;
        put16(&mut b, opt, PE32_OPTIONAL_MAGIC);
        put32(&mut b, opt + 16, 0x1000);
        put32(&mut b, opt + 28, 0x0040_0000);
        put32(&mut b, opt + 32, 0x1000);
        put32(&mut b, opt + 36, 0x200);
        put32(&mut b, opt + 56, 0x3000);
        put32(&mut b, opt + 60, 0x200);
        put32(&mut b, opt + 92, 16);
        let sh = opt + 0xE0;
        b[sh..sh + 8].copy_from_slice(b".text\0\0\0");
        put32(&mut b, sh + 8, 0x100);
        put32(&mut b, sh + 12, 0x1000);
        put32(&mut b, sh + 16, 0x200);
        put32(&mut b, sh + 20, 0x200);
        put32(&mut b, sh + 36, 0x6000_0020);
        b[0x200..0x204].copy_from_slice(b"CODE");
        b
    }

    #[test]
    fn maps_headers_and_raw_sections_without_overwriting_zero_fill() {
        let file = fixture();
        let mut mapped = vec![0xAAu8; 0x3000];
        let image = map_pe32_image(&file, &mut mapped).unwrap();
        assert_eq!(image.size_of_image, 0x3000);
        assert_eq!(&mapped[..2], b"MZ");
        assert_eq!(&mapped[0x1000..0x1004], b"CODE");
        assert_eq!(&mapped[0x1004..0x1010], &[0; 12]);
        assert_eq!(
            map_pe32_image(&file, &mut vec![0u8; 0x1000]).unwrap_err(),
            PeError::InvalidImageLayout
        );
    }

    #[test]
    fn parses_pe32_i386_headers_and_sections() {
        let file = fixture();
        let image = Pe32Image::parse(&file).unwrap();
        assert_eq!(image.image_base, GuestAddr(0x0040_0000));
        assert_eq!(image.entry_point, GuestAddr(0x0040_1000));
        assert_eq!(image.sections[0].display_name(), ".text");
        assert_eq!(image.file_offset_for_rva(0x1000, 4), Some(0x200));
        assert_eq!(image.file_offset_for_rva(0x1200, 1), None);
    }

    #[test]
    fn rejects_non_pe_and_truncated_inputs() {
        assert_eq!(
            Pe32Image::parse(b"nope").unwrap_err(),
            PeError::Truncated("DOS header")
        );
        let mut file = fixture();
        file[0] = b'X';
        assert_eq!(
            Pe32Image::parse(&file).unwrap_err(),
            PeError::InvalidDosSignature
        );
        let mut file = fixture();
        put16(&mut file, 0x84, 0x8664);
        assert_eq!(
            Pe32Image::parse(&file).unwrap_err(),
            PeError::UnsupportedMachine(0x8664)
        );
    }

    #[test]
    fn resolves_bounded_ascii_strings() {
        let file = fixture();
        let image = Pe32Image::parse(&file).unwrap();
        assert_eq!(image.read_c_string_rva(&file, 0x1000, 16).unwrap(), b"CODE");
    }

    #[test]
    fn parses_named_and_ordinal_imports() {
        let mut file = fixture();
        let opt = 0x98;
        // IMAGE_DIRECTORY_ENTRY_IMPORT
        put32(&mut file, opt + PE32_DATA_DIRECTORY_OFFSET + 8, 0x1000);
        put32(&mut file, opt + PE32_DATA_DIRECTORY_OFFSET + 12, 40);

        // IMAGE_IMPORT_DESCRIPTOR at RVA 0x1000 (file offset 0x200).
        put32(&mut file, 0x200, 0x1050); // OriginalFirstThunk
        put32(&mut file, 0x20c, 0x1040); // Name
        put32(&mut file, 0x210, 0x1070); // FirstThunk
                                         // Second descriptor is the all-zero terminator.
        file[0x240..0x248].copy_from_slice(b"FC3.dll\0");
        put32(&mut file, 0x250, 0x1060); // import-by-name RVA
        put32(&mut file, 0x254, 0x8000_002A); // ordinal 42
                                              // Null thunk terminator is already zero at 0x258.
        put16(&mut file, 0x260, 7); // hint
        file[0x262..0x26A].copy_from_slice(b"RunGame\0");

        let image = Pe32Image::parse(&file).unwrap();
        let imports = image.parse_imports(&file).unwrap();
        assert_eq!(imports.len(), 1);
        assert_eq!(imports[0].name, b"FC3.dll");
        assert_eq!(imports[0].first_thunk, 0x1070);
        assert_eq!(
            imports[0].symbols,
            vec![
                PeImportSymbol::Name {
                    hint: 7,
                    name: b"RunGame".to_vec()
                },
                PeImportSymbol::Ordinal(42),
            ]
        );
    }

    #[test]
    fn treats_security_directory_as_a_file_offset() {
        let mut file = fixture();
        let opt = 0x98;
        let security = opt + PE32_DATA_DIRECTORY_OFFSET + 4 * 8;
        put32(&mut file, security, 0x300);
        put32(&mut file, security + 4, 0x80);
        assert!(Pe32Image::parse(&file).is_ok());

        put32(&mut file, security, 0x3F0);
        put32(&mut file, security + 4, 0x40);
        assert_eq!(
            Pe32Image::parse(&file).unwrap_err(),
            PeError::DirectoryOutOfFile(4)
        );
    }

    #[test]
    fn parses_tls_directory_and_bounds_callback_array() {
        let mut image = vec![0u8; 0x3000];
        image[0..2].copy_from_slice(b"MZ");
        put32(&mut image, 0x3c, 0x80);
        put32(&mut image, 0x80, PE_MAGIC);
        put16(&mut image, 0x84, IMAGE_FILE_MACHINE_I386);
        put16(&mut image, 0x86, 1);
        put16(&mut image, 0x94, 0xE0);
        let opt = 0x98;
        put16(&mut image, opt, PE32_OPTIONAL_MAGIC);
        put32(&mut image, opt + 28, 0x0040_0000);
        put32(&mut image, opt + 56, 0x3000);
        put32(&mut image, opt + 92, 16);
        put32(&mut image, opt + PE32_DATA_DIRECTORY_OFFSET + 9 * 8, 0x2300);
        put32(&mut image, opt + PE32_DATA_DIRECTORY_OFFSET + 9 * 8 + 4, 24);
        put32(&mut image, 0x2300, 0x0040_2400);
        put32(&mut image, 0x2304, 0x0040_2408);
        put32(&mut image, 0x2308, 0x0040_2500);
        put32(&mut image, 0x230C, 0x0040_2600);
        put32(&mut image, 0x2310, 16);
        put32(&mut image, 0x2600, 0x0040_1100);
        put32(&mut image, 0x2604, 0x0040_1200);
        put32(&mut image, 0x2608, 0);

        let tls = parse_mapped_tls(&image).unwrap().unwrap();
        assert_eq!(tls.template_start, 0x0040_2400);
        assert_eq!(tls.template_end, 0x0040_2408);
        assert_eq!(tls.zero_fill, 16);
        assert_eq!(tls.callbacks, vec![0x0040_1100, 0x0040_1200]);

        for i in 0..256 {
            put32(&mut image, 0x2600 + i * 4, 0x0040_1100);
        }
        assert_eq!(
            parse_mapped_tls(&image).unwrap().unwrap().callbacks.len(),
            256
        );
        put32(&mut image, 0x2600 + 256 * 4, 0x0040_1300);
        assert_eq!(
            parse_mapped_tls(&image).unwrap_err(),
            PeError::UnterminatedTlsCallbacks
        );
    }

    #[test]
    fn applies_mapped_highlow_relocations_with_checked_bounds() {
        let mut image = vec![0u8; 0x3000];
        image[0..2].copy_from_slice(b"MZ");
        put32(&mut image, 0x3c, 0x80);
        put32(&mut image, 0x80, PE_MAGIC);
        put16(&mut image, 0x84, IMAGE_FILE_MACHINE_I386);
        put16(&mut image, 0x86, 1);
        put16(&mut image, 0x94, 0xE0);
        let opt = 0x98;
        put16(&mut image, opt, PE32_OPTIONAL_MAGIC);
        put32(&mut image, opt + 28, 0x0040_0000);
        put32(&mut image, opt + 56, 0x3000);
        put32(&mut image, opt + 92, 16);
        put32(&mut image, opt + PE32_DATA_DIRECTORY_OFFSET + 5 * 8, 0x2200);
        put32(&mut image, opt + PE32_DATA_DIRECTORY_OFFSET + 5 * 8 + 4, 12);
        put32(&mut image, 0x2200, 0x1000);
        put32(&mut image, 0x2204, 12);
        put16(&mut image, 0x2208, 0x3020);
        put16(&mut image, 0x220A, 0);
        put32(&mut image, 0x1020, 0x0040_1234);

        assert_eq!(
            apply_mapped_relocations(&mut image, 0x0010_0000).unwrap(),
            1
        );
        assert_eq!(read_u32(&image, 0x1020).unwrap(), 0x0050_1234);
        assert_eq!(apply_mapped_relocations(&mut image, 0).unwrap(), 0);

        put32(
            &mut image,
            opt + PE32_DATA_DIRECTORY_OFFSET + 5 * 8 + 4,
            0x1000,
        );
        assert_eq!(
            apply_mapped_relocations(&mut image, 0x1000).unwrap_err(),
            PeError::DirectoryOutOfImage(5)
        );
    }

    #[test]
    fn parses_mapped_named_ordinal_and_forwarded_exports() {
        let mut image = vec![0u8; 0x3000];
        image[0..2].copy_from_slice(b"MZ");
        put32(&mut image, 0x3c, 0x80);
        put32(&mut image, 0x80, PE_MAGIC);
        put16(&mut image, 0x84, IMAGE_FILE_MACHINE_I386);
        put16(&mut image, 0x86, 1);
        put16(&mut image, 0x94, 0xE0);
        let opt = 0x98;
        put16(&mut image, opt, PE32_OPTIONAL_MAGIC);
        put32(&mut image, opt + 56, 0x3000);
        put32(&mut image, opt + 92, 16);
        put32(&mut image, opt + PE32_DATA_DIRECTORY_OFFSET, 0x2000);
        put32(&mut image, opt + PE32_DATA_DIRECTORY_OFFSET + 4, 0x100);
        put32(&mut image, 0x2000 + 16, 10);
        put32(&mut image, 0x2000 + 20, 3);
        put32(&mut image, 0x2000 + 24, 2);
        put32(&mut image, 0x2000 + 28, 0x2080);
        put32(&mut image, 0x2000 + 32, 0x2090);
        put32(&mut image, 0x2000 + 36, 0x20A0);
        put32(&mut image, 0x2080, 0x1100);
        put32(&mut image, 0x2084, 0x20B0);
        put32(&mut image, 0x2088, 0x1200);
        put32(&mut image, 0x2090, 0x20C0);
        put32(&mut image, 0x2094, 0x20C8);
        put16(&mut image, 0x20A0, 2);
        put16(&mut image, 0x20A2, 2);
        image[0x20B0..0x20BF].copy_from_slice(b"OTHER.dll.Func\0");
        image[0x20C0..0x20C8].copy_from_slice(b"RunGame\0");
        image[0x20C8..0x20CE].copy_from_slice(b"Start\0");

        let exports = parse_mapped_exports(&image).unwrap();
        assert_eq!(exports.len(), 4);
        assert_eq!(exports[0].ordinal, 10);
        assert_eq!(exports[0].address_rva, 0x1100);
        assert_eq!(exports[0].name, None);
        assert_eq!(exports[1].ordinal, 11);
        assert_eq!(
            exports[1].forwarder.as_deref(),
            Some(&b"OTHER.dll.Func"[..])
        );
        assert_eq!(exports[2].ordinal, 12);
        assert_eq!(exports[2].name.as_deref(), Some(&b"RunGame"[..]));
        assert_eq!(exports[3].ordinal, 12);
        assert_eq!(exports[3].name.as_deref(), Some(&b"Start"[..]));
    }

    #[test]
    fn parses_imports_from_a_mapped_image() {
        let mut image = vec![0u8; 0x3000];
        image[0..2].copy_from_slice(b"MZ");
        put32(&mut image, 0x3c, 0x80);
        put32(&mut image, 0x80, PE_MAGIC);
        put16(&mut image, 0x84, IMAGE_FILE_MACHINE_I386);
        put16(&mut image, 0x86, 1);
        put16(&mut image, 0x94, 0xE0);
        let opt = 0x98;
        put16(&mut image, opt, PE32_OPTIONAL_MAGIC);
        put32(&mut image, opt + 28, 0x0040_0000);
        put32(&mut image, opt + 56, 0x3000);
        put32(&mut image, opt + 92, 16);
        put32(&mut image, opt + PE32_DATA_DIRECTORY_OFFSET + 8, 0x2000);
        put32(&mut image, opt + PE32_DATA_DIRECTORY_OFFSET + 12, 40);

        put32(&mut image, 0x2000, 0x2100);
        put32(&mut image, 0x200C, 0x2080);
        put32(&mut image, 0x2010, 0x2140);
        image[0x2080..0x2088].copy_from_slice(b"FC3.dll\0");
        put32(&mut image, 0x2100, 0x2160);
        put32(&mut image, 0x2104, 0x8000_002A);
        put16(&mut image, 0x2160, 9);
        image[0x2162..0x216A].copy_from_slice(b"RunGame\0");

        let modules = parse_mapped_imports(&image).unwrap();
        assert_eq!(modules.len(), 1);
        assert_eq!(modules[0].name, b"FC3.dll");
        assert_eq!(modules[0].first_thunk, 0x2140);
        assert_eq!(
            modules[0].symbols,
            vec![
                PeImportSymbol::Name {
                    hint: 9,
                    name: b"RunGame".to_vec()
                },
                PeImportSymbol::Ordinal(42),
            ]
        );
    }

    #[test]
    fn rejects_truncated_import_directory() {
        let mut file = fixture();
        let opt = 0x98;
        put32(&mut file, opt + PE32_DATA_DIRECTORY_OFFSET + 8, 0x1000);
        put32(&mut file, opt + PE32_DATA_DIRECTORY_OFFSET + 12, 12);
        let image = Pe32Image::parse(&file).unwrap();
        assert_eq!(
            image.parse_imports(&file),
            Err(PeError::InvalidImportDirectory)
        );
    }

    #[test]
    fn rejects_section_ranges_outside_image() {
        let mut file = fixture();
        put32(&mut file, 0x178 + 12, 0x2F00);
        assert!(matches!(
            Pe32Image::parse(&file),
            Err(PeError::InvalidSectionRange(0))
        ));
    }

    #[test]
    fn parses_forwarder_names_with_dll_suffix_and_ordinals() {
        assert_eq!(
            parse_export_forwarder(b"OTHER.dll.Func"),
            Ok(PeForwarderTarget::Name {
                dll: b"OTHER.dll".to_vec(),
                symbol: b"Func".to_vec()
            })
        );
        assert_eq!(
            parse_export_forwarder(b"kernel32.Sleep"),
            Ok(PeForwarderTarget::Name {
                dll: b"kernel32".to_vec(),
                symbol: b"Sleep".to_vec()
            })
        );
        assert_eq!(
            parse_export_forwarder(b"NTDLL.#123"),
            Ok(PeForwarderTarget::Ordinal {
                dll: b"NTDLL".to_vec(),
                ordinal: 123
            })
        );
    }

    #[test]
    fn rejects_malformed_and_overflowing_forwarders() {
        for value in [
            &b""[..],
            &b"Func"[..],
            &b".Func"[..],
            &b"DLL."[..],
            &b"DLL.#"[..],
            &b"DLL.#0"[..],
            &b"DLL.#65536"[..],
            &b"DLL.#1x"[..],
        ] {
            assert!(parse_export_forwarder(value).is_err(), "accepted {value:?}");
        }
    }
}
