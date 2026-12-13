//! Pack a single executable RAM segment as an ESP ROM boot image.

use crate::chip::{Chip, FlashConfig};

use sha2::{Digest, Sha256};

const ELF_HEADER_SIZE: usize = 52;
const PROGRAM_HEADER_SIZE: usize = 32;
const PT_LOAD: u32 = 1;
const PF_EXECUTE: u32 = 1;
const ESP_HEADER_SIZE: usize = 24;
const SEGMENT_HEADER_SIZE: usize = 8;
const SEGMENT_DATA_OFFSET: usize = ESP_HEADER_SIZE + SEGMENT_HEADER_SIZE;
const SHA256_SIZE: usize = 32;

fn read_u16(bytes: &[u8], offset: usize) -> u16 {
    u16::from_le_bytes(bytes[offset..offset + 2].try_into().unwrap())
}

fn read_u32(bytes: &[u8], offset: usize) -> u32 {
    u32::from_le_bytes(bytes[offset..offset + 4].try_into().unwrap())
}

fn boot_header(
    entry: u32,
    chip: Chip,
    flash: FlashConfig,
) -> Result<[u8; ESP_HEADER_SIZE], String> {
    let mut header = [0; ESP_HEADER_SIZE];
    header[..2].copy_from_slice(&[0xe9, 1]); // Image magic and one segment.
    header[2..4].copy_from_slice(&flash.image_codes(chip)?);
    header[4..8].copy_from_slice(&entry.to_le_bytes());
    header[8] = 0xee; // Default flash WP pin.
    header[12..14].copy_from_slice(&chip.id().to_le_bytes());
    header[17..19].copy_from_slice(&u16::MAX.to_le_bytes()); // Any chip revision.
    header[23] = 1; // A SHA-256 digest follows the padded image.
    Ok(header)
}

fn check_segment(chip: Chip, entry: u32, address: u32, size: u32) -> Result<(), String> {
    if size == 0 || address % 4 != 0 || size % 4 != 0 {
        return Err("IRAM segment must be nonempty and 4-byte aligned".into());
    }
    let iram = chip.image_iram();
    let end = address
        .checked_add(size)
        .filter(|end| address >= iram.start && *end <= iram.end)
        .ok_or_else(|| format!("Segment is outside the {chip} IRAM window"))?;
    if !(address..end).contains(&entry) || entry % 4 != 0 {
        return Err("Entry point must be 4-byte aligned and inside the segment".into());
    }
    Ok(())
}

fn xor_checksum(data: &[u8]) -> u8 {
    data.iter().fold(0xef, |checksum, byte| checksum ^ byte)
}

fn checksum_offset(data_end: usize) -> usize {
    data_end | 15 // The checksum occupies the last byte of a 16-byte block.
}

fn read_program(elf: &[u8], chip: Chip) -> Result<(u32, u32, &[u8]), String> {
    if elf.len() < ELF_HEADER_SIZE {
        return Err("ELF header is truncated".into());
    }
    if &elf[..7] != b"\x7fELF\x01\x01\x01"
        || read_u16(elf, 16) != 2 // ET_EXEC
        || read_u16(elf, 18) != 243 // EM_RISCV
        || read_u32(elf, 20) != 1
    {
        return Err("Expected a little-endian 32-bit RISC-V ELF executable".into());
    }

    let entry = read_u32(elf, 24);
    let table_offset = read_u32(elf, 28) as usize;
    let stride = read_u16(elf, 42) as usize;
    let count = read_u16(elf, 44) as usize;
    if stride != PROGRAM_HEADER_SIZE {
        return Err("Invalid ELF program header table".into());
    }
    let table = elf
        .get(table_offset..)
        .and_then(|tail| tail.get(..count * stride))
        .ok_or("Invalid ELF program header table")?;

    let mut loads = table
        .chunks_exact(stride)
        .filter(|segment| read_u32(segment, 0) == PT_LOAD);
    let segment = loads
        .next()
        .ok_or("Expected exactly one loadable ELF segment")?;
    if loads.next().is_some() {
        return Err("Expected exactly one loadable ELF segment".into());
    }

    let offset = read_u32(segment, 4) as usize;
    let address = read_u32(segment, 8);
    let physical_address = read_u32(segment, 12);
    let size = read_u32(segment, 16);
    let memory_size = read_u32(segment, 20);
    let flags = read_u32(segment, 24);
    if flags & PF_EXECUTE == 0 || address != physical_address || size != memory_size {
        return Err("Expected an executable segment with all bytes present in the ELF".into());
    }
    check_segment(chip, entry, address, size)?;
    let data = elf
        .get(offset..)
        .and_then(|tail| tail.get(..size as usize))
        .ok_or("ELF segment data is truncated")?;
    Ok((entry, address, data))
}

pub fn pack_image(elf: &[u8], chip: Chip, flash: FlashConfig) -> Result<Vec<u8>, String> {
    let (entry, address, data) = read_program(elf, chip)?;
    let checksum_index = checksum_offset(SEGMENT_DATA_OFFSET + data.len());
    let mut image = Vec::with_capacity(checksum_index + 1 + SHA256_SIZE);
    image.extend_from_slice(&boot_header(entry, chip, flash)?);
    image.extend_from_slice(&address.to_le_bytes());
    image.extend_from_slice(&(data.len() as u32).to_le_bytes());
    image.extend_from_slice(data);
    image.resize(checksum_index, 0);
    image.push(xor_checksum(data));
    let sha256 = Sha256::digest(&image);
    image.extend_from_slice(&sha256);
    Ok(image)
}

/// Validate the complete image before the serial tool erases any SPI flash.
pub fn check_image(image: &[u8], chip: Chip, flash: FlashConfig) -> Result<(), String> {
    if image.len() < SEGMENT_DATA_OFFSET {
        return Err("Boot image header is truncated".into());
    }
    let entry = read_u32(image, 4);
    let expected_header = boot_header(entry, chip, flash)?;
    if image[..2] != expected_header[..2] {
        return Err("Expected a single-segment ROM boot image".into());
    }
    let image_chip_id = read_u16(image, 12);
    if image_chip_id != chip.id() {
        return Err(format!(
            "Image chip ID {image_chip_id} does not match {chip} ({})",
            chip.id()
        ));
    }
    if image[2..4] != expected_header[2..4] {
        return Err("Image flash parameters do not match the selected flash configuration".into());
    }
    if image[..ESP_HEADER_SIZE] != expected_header {
        return Err(format!("Expected the {chip} ROM boot image header"));
    }
    let address = read_u32(image, ESP_HEADER_SIZE);
    let size = read_u32(image, ESP_HEADER_SIZE + 4);
    check_segment(chip, entry, address, size)?;

    let data_end = SEGMENT_DATA_OFFSET + size as usize;
    let checksum_index = checksum_offset(data_end);
    let digest_offset = checksum_index + 1;
    if image.len() != digest_offset + SHA256_SIZE {
        return Err("Boot image length does not match its segment header".into());
    }
    if image[data_end..checksum_index]
        .iter()
        .any(|&byte| byte != 0)
        || image[checksum_index] != xor_checksum(&image[SEGMENT_DATA_OFFSET..data_end])
    {
        return Err("Invalid boot image padding or segment checksum".into());
    }
    if image[digest_offset..] != Sha256::digest(&image[..digest_offset])[..] {
        return Err("Boot image SHA-256 does not match".into());
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    // The smallest executable ELF used to exercise the segment parser and image format.
    fn tiny_elf(address: u32) -> Vec<u8> {
        const DATA_OFFSET: usize = ELF_HEADER_SIZE + PROGRAM_HEADER_SIZE;
        let mut elf = vec![0; DATA_OFFSET + 4];
        elf[..7].copy_from_slice(b"\x7fELF\x01\x01\x01");
        elf[16..18].copy_from_slice(&2u16.to_le_bytes()); // ET_EXEC
        elf[18..20].copy_from_slice(&243u16.to_le_bytes()); // EM_RISCV
        elf[20..24].copy_from_slice(&1u32.to_le_bytes()); // EV_CURRENT
        elf[24..28].copy_from_slice(&address.to_le_bytes());
        elf[28..32].copy_from_slice(&(ELF_HEADER_SIZE as u32).to_le_bytes());
        elf[40..42].copy_from_slice(&(ELF_HEADER_SIZE as u16).to_le_bytes());
        elf[42..44].copy_from_slice(&(PROGRAM_HEADER_SIZE as u16).to_le_bytes());
        elf[44..46].copy_from_slice(&1u16.to_le_bytes());

        let program = [
            PT_LOAD,
            DATA_OFFSET as u32,
            address,
            address,
            4, // File bytes.
            4, // Memory bytes.
            PF_EXECUTE,
            4, // Alignment.
        ];
        for (field, value) in elf[ELF_HEADER_SIZE..DATA_OFFSET]
            .chunks_exact_mut(4)
            .zip(program)
        {
            field.copy_from_slice(&value.to_le_bytes());
        }
        elf[DATA_OFFSET..].copy_from_slice(&[0x13, 0, 0, 0]); // nop
        elf
    }

    #[test]
    fn rejects_bad_elf_offsets() {
        let chip = Chip::Esp32c3;
        let flash = FlashConfig::new(chip, 4, "dio", 40).unwrap();
        let mut elf = tiny_elf(chip.image_iram().start);
        assert!(pack_image(&elf[..ELF_HEADER_SIZE - 1], chip, flash).is_err());
        assert!(pack_image(&elf[..elf.len() - 1], chip, flash).is_err());
        elf[28..32].copy_from_slice(&u32::MAX.to_le_bytes());
        assert!(pack_image(&elf, chip, flash).is_err());
    }

    #[test]
    fn round_trip_and_reject_corruption() {
        let chip = Chip::Esp32c3;
        let flash = FlashConfig::new(chip, 4, "dio", 40).unwrap();
        let image = pack_image(&tiny_elf(chip.image_iram().start), chip, flash).unwrap();
        assert_eq!(&image[..4], &[0xe9, 1, 2, 0x20]);
        assert_eq!(image.len(), 80);
        assert_eq!(image[47], 0xfc); // 0xef XOR 0x13.
        check_image(&image, chip, flash).unwrap();
        assert!(check_image(&image[..image.len() - 1], chip, flash).is_err());
        for offset in [0, SEGMENT_DATA_OFFSET, 47, 79] {
            let mut corrupted = image.clone();
            corrupted[offset] ^= 1;
            assert!(check_image(&corrupted, chip, flash).is_err());
        }
    }

    #[test]
    fn checks_c2_address_chip_id_and_flash_geometry() {
        let chip = Chip::Esp32c2;
        let flash = FlashConfig::new(chip, 2, "dio", 30).unwrap();
        let image = pack_image(&tiny_elf(chip.image_iram().start), chip, flash).unwrap();
        check_image(&image, chip, flash).unwrap();
        assert_eq!(&image[..4], &[0xe9, 1, 2, 0x10]);
        assert_eq!(read_u16(&image, 12), 12);
        let c3 = Chip::Esp32c3;
        let c3_flash = FlashConfig::new(c3, 4, "dio", 40).unwrap();
        assert!(check_image(&image, c3, c3_flash)
            .unwrap_err()
            .contains("chip ID 12"));
        let four_mib = FlashConfig::new(chip, 4, "dio", 30).unwrap();
        assert!(check_image(&image, chip, four_mib)
            .unwrap_err()
            .contains("flash parameters"));
        assert!(pack_image(&tiny_elf(chip.image_iram().end), chip, flash)
            .unwrap_err()
            .contains("IRAM window"));
    }
}
