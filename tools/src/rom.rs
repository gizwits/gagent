//! ESP32-C2 and ESP32-C3 serial downloader. Flash commands run directly in ROM.

use crate::chip::{Chip, FlashConfig};
use md5::{Digest, Md5};
use serialport::SerialPort;
use std::io::{self, ErrorKind};
use std::time::{Duration, Instant};

const SYNC: u8 = 0x08;
const READ_REG: u8 = 0x0a;
const GET_SECURITY_INFO: u8 = 0x14;
const SPI_ATTACH: u8 = 0x0d;
const SPI_SET_PARAMS: u8 = 0x0b;
const FLASH_BEGIN: u8 = 0x02;
const FLASH_DATA: u8 = 0x03;
const SPI_FLASH_MD5: u8 = 0x13;

const ERASE_SECTOR: u32 = 4096;
const WRITE_BLOCK: usize = 1024;
const SECURE_BOOT_ENABLED: u32 = 1 << 0;
const SECURE_DOWNLOAD_ENABLED: u32 = 1 << 2;
const C2_EFUSE_RD_BLK2_DATA7: u32 = 0x6000_885c;
const MIB: u32 = 1024 * 1024;

const PACKET_HEADER_LEN: usize = 8;
const ROM_STATUS_LEN: usize = 4;
const SLIP_END: u8 = 0xc0;
const SLIP_ESCAPE: u8 = 0xdb;
const COMMAND_TIMEOUT: Duration = Duration::from_secs(3);

pub struct RomLoader<'a> {
    port: &'a mut dyn SerialPort,
    chip: Chip,
    pending: Vec<u8>,
    saw_delimiter: bool,
}

struct SecurityInfo {
    flags: u32,
    flash_crypt_count: u8,
    chip_id: u32,
}

struct Reply {
    value: u32,
    data: Vec<u8>,
}

impl<'a> RomLoader<'a> {
    pub fn new(port: &'a mut dyn SerialPort, chip: Chip) -> Self {
        Self {
            port,
            chip,
            pending: Vec::new(),
            saw_delimiter: false,
        }
    }

    pub fn sync(&mut self, attempts: usize) -> Result<(), String> {
        let mut pattern = [0x55; 36];
        pattern[..4].copy_from_slice(&[0x07, 0x07, 0x12, 0x20]);
        for _ in 0..attempts {
            match self.command(SYNC, &pattern, 0, Duration::from_millis(250)) {
                Ok(_) => return Ok(()),
                Err(error) if error.kind() == ErrorKind::TimedOut => continue,
                Err(error) => return Err(format!("ROM SYNC failed: {error}")),
            }
        }
        Err(format!("No response from the {} ROM downloader", self.chip))
    }

    pub fn chip_id(&mut self) -> Result<u32, String> {
        Ok(self.security_info(Duration::from_millis(750))?.chip_id)
    }

    pub fn flash(&mut self, image: &[u8], flash: FlashConfig) -> Result<(), String> {
        let flash_size = flash.size_bytes();
        if image.is_empty() || image.len() > flash_size as usize {
            return Err(format!(
                "Invalid image length for the {} MiB SPI flash",
                flash_size / MIB
            ));
        }

        let info = self.security_info(COMMAND_TIMEOUT)?;
        if info.chip_id != u32::from(self.chip.id()) {
            return Err(format!(
                "ROM reported chip ID {}, expected {} (ID {})",
                info.chip_id,
                self.chip,
                self.chip.id()
            ));
        }
        if info.flags & (SECURE_BOOT_ENABLED | SECURE_DOWNLOAD_ENABLED) != 0 {
            return Err("The board has Secure Boot or Secure Download enabled".into());
        }
        if info.flash_crypt_count.count_ones() % 2 != 0 {
            return Err("The board has flash encryption enabled".into());
        }
        if self.chip == Chip::Esp32c2 {
            let capacity = self.flash_size()?;
            if capacity != flash_size {
                return Err(format!(
                    "{} eFuse reports {} MiB embedded flash, selected board uses {} MiB",
                    self.chip,
                    capacity / MIB,
                    flash_size / MIB
                ));
            }
            println!(
                "{} ROM and {} MiB embedded flash verified.",
                self.chip,
                capacity / MIB
            );
        }

        self.exchange(SPI_ATTACH, &words(&[0, 0]), 0, COMMAND_TIMEOUT)?;
        let params = words(&[0, flash_size, 64 * 1024, ERASE_SECTOR, 256, 0xffff]);
        self.exchange(SPI_SET_PARAMS, &params, 0, COMMAND_TIMEOUT)?;

        let size = image.len() as u32;
        let blocks = image.len().div_ceil(WRITE_BLOCK) as u32;
        let erase_size = size.div_ceil(ERASE_SECTOR) * ERASE_SECTOR;
        println!("Writing {size} bytes at flash offset 0x0 (erasing {erase_size} bytes)");
        // The ROM rounds the requested image length up to whole flash sectors.
        let begin = words(&[size, blocks, WRITE_BLOCK as u32, 0, 0]);
        self.exchange(FLASH_BEGIN, &begin, 0, Duration::from_secs(15))?;

        for (sequence, chunk) in image.chunks(WRITE_BLOCK).enumerate() {
            let mut data = words(&[WRITE_BLOCK as u32, sequence as u32, 0, 0]);
            let header_len = data.len();
            data.extend_from_slice(chunk);
            data.resize(header_len + WRITE_BLOCK, 0xff);
            let checksum = data[header_len..].iter().fold(0xef, |sum, byte| sum ^ byte);
            self.exchange(FLASH_DATA, &data, checksum, COMMAND_TIMEOUT)?;
        }

        let region = words(&[0, size, 0, 0]);
        let actual = self
            .exchange(SPI_FLASH_MD5, &region, 0, Duration::from_secs(10))?
            .data;
        let expected = format!("{:x}", Md5::digest(image));
        // The ROM returns an ASCII hexadecimal digest.
        if !actual.eq_ignore_ascii_case(expected.as_bytes()) {
            let actual = String::from_utf8_lossy(&actual);
            return Err(format!(
                "Flash MD5 mismatch (expected {expected}, got {actual:?})"
            ));
        }
        // Leave the ROM running so the caller can reset the chip via the board's EN line.
        Ok(())
    }

    /// Return the embedded flash capacity in bytes. The caller must verify the C2 ROM identity first.
    pub fn flash_size(&mut self) -> Result<u32, String> {
        if self.chip != Chip::Esp32c2 {
            return Err("The embedded flash capacity probe requires ESP32-C2".into());
        }
        // ESP8684 modules use in-package flash. Decode the eFuse capacity before SPI setup.
        let word = self.exchange(
            READ_REG,
            &words(&[C2_EFUSE_RD_BLK2_DATA7]),
            0,
            COMMAND_TIMEOUT,
        )?;
        if !word.data.is_empty() {
            return Err("Unexpected ROM register reply length".into());
        }
        match word.value >> 29 {
            1 => Ok(4 * MIB),
            2 => Ok(2 * MIB),
            3 => Ok(MIB),
            code => Err(format!(
                "Unrecognized ESP32-C2 embedded flash capacity code {code}"
            )),
        }
    }

    fn security_info(&mut self, timeout: Duration) -> Result<SecurityInfo, String> {
        let body = self.exchange(GET_SECURITY_INFO, &[], 0, timeout)?.data;
        if body.len() != 20 {
            return Err("Unexpected ROM security-info reply length".into());
        }
        Ok(SecurityInfo {
            flags: u32::from_le_bytes(body[..4].try_into().unwrap()),
            flash_crypt_count: body[4],
            chip_id: u32::from_le_bytes(body[12..16].try_into().unwrap()),
        })
    }

    fn exchange(
        &mut self,
        opcode: u8,
        payload: &[u8],
        checksum: u8,
        timeout: Duration,
    ) -> Result<Reply, String> {
        self.command(opcode, payload, checksum, timeout)
            .map_err(|error| format!("ROM command 0x{opcode:02x}: {error}"))
    }

    fn command(
        &mut self,
        opcode: u8,
        payload: &[u8],
        checksum: u8,
        timeout: Duration,
    ) -> io::Result<Reply> {
        let len = u16::try_from(payload.len()).map_err(io::Error::other)?;
        let mut request = Vec::with_capacity(PACKET_HEADER_LEN + payload.len());
        request.extend([0, opcode]);
        request.extend(len.to_le_bytes());
        request.extend(u32::from(checksum).to_le_bytes());
        request.extend_from_slice(payload);

        let deadline = Instant::now() + timeout;
        let frame = slip_encode(&request);
        let mut bytes = frame.as_slice();
        while !bytes.is_empty() {
            self.set_deadline(deadline)?;
            match self.port.write(bytes) {
                Ok(0) => return Err(io::Error::from(ErrorKind::WriteZero)),
                Ok(count) => bytes = &bytes[count..],
                Err(error) if error.kind() == ErrorKind::Interrupted => continue,
                Err(error) => return Err(error),
            }
        }

        loop {
            let packet = self.read_packet(deadline)?;
            if packet.len() < PACKET_HEADER_LEN || packet[0] != 1 || packet[1] != opcode {
                continue;
            }
            let body = &packet[PACKET_HEADER_LEN..];
            let length = usize::from(u16::from_le_bytes([packet[2], packet[3]]));
            if body.len() != length {
                continue;
            }
            if body.len() < ROM_STATUS_LEN {
                return Err(io::Error::other("incomplete status in the ROM response"));
            }
            let status = body.len() - ROM_STATUS_LEN;
            if body[status] != 0 {
                return Err(io::Error::other(format!(
                    "ROM reported error 0x{:02x}",
                    body[status + 1]
                )));
            }
            return Ok(Reply {
                value: u32::from_le_bytes(packet[4..8].try_into().unwrap()),
                data: body[..status].to_vec(),
            });
        }
    }

    fn read_packet(&mut self, deadline: Instant) -> io::Result<Vec<u8>> {
        loop {
            if let Some(end) = self.pending.iter().position(|byte| *byte == SLIP_END) {
                let packet = if self.saw_delimiter && end != 0 {
                    slip_decode(&self.pending[..end])
                } else {
                    None
                };
                self.pending.drain(..=end);
                self.saw_delimiter = true;
                if let Some(packet) = packet {
                    return Ok(packet);
                }
                continue;
            }

            // Bound buffering when the serial port is printing startup text.
            if self.pending.len() > 1024 {
                self.pending.clear();
                self.saw_delimiter = false;
            }
            self.set_deadline(deadline)?;
            let mut bytes = [0; 256];
            match self.port.read(&mut bytes) {
                Ok(0) => return Err(io::Error::other("serial port disconnected")),
                Ok(count) => self.pending.extend_from_slice(&bytes[..count]),
                Err(error) if error.kind() == ErrorKind::Interrupted => continue,
                Err(error) => return Err(error),
            }
        }
    }

    fn set_deadline(&mut self, deadline: Instant) -> io::Result<()> {
        let remaining = deadline.saturating_duration_since(Instant::now());
        if remaining.is_zero() {
            return Err(io::Error::from(ErrorKind::TimedOut));
        }
        self.port.set_timeout(remaining).map_err(io::Error::other)
    }
}

fn words(values: &[u32]) -> Vec<u8> {
    values.iter().flat_map(|word| word.to_le_bytes()).collect()
}

fn slip_encode(packet: &[u8]) -> Vec<u8> {
    let mut frame = Vec::with_capacity(packet.len() + 2);
    frame.push(SLIP_END);
    for &byte in packet {
        match byte {
            SLIP_END => frame.extend([SLIP_ESCAPE, 0xdc]),
            SLIP_ESCAPE => frame.extend([SLIP_ESCAPE, 0xdd]),
            _ => frame.push(byte),
        }
    }
    frame.push(SLIP_END);
    frame
}

fn slip_decode(frame: &[u8]) -> Option<Vec<u8>> {
    let mut packet = Vec::with_capacity(frame.len());
    let mut bytes = frame.iter().copied();
    while let Some(byte) = bytes.next() {
        let byte = if byte == SLIP_ESCAPE {
            match bytes.next()? {
                0xdc => SLIP_END,
                0xdd => SLIP_ESCAPE,
                _ => return None,
            }
        } else {
            byte
        };
        packet.push(byte);
    }
    Some(packet)
}

#[cfg(test)]
mod tests {
    use super::*;
    use serialport::TTYPort;
    use std::io::{BufRead, BufReader, Write};

    fn reply(rom: &mut TTYPort, opcode: u8, value: u32, data: &[u8]) {
        let mut packet = vec![1, opcode];
        packet.extend(((data.len() + ROM_STATUS_LEN) as u16).to_le_bytes());
        packet.extend(value.to_le_bytes());
        packet.extend(data);
        packet.extend([0; ROM_STATUS_LEN]);
        rom.write_all(&slip_encode(&packet)).unwrap();
    }

    fn reply_security_info(rom: &mut TTYPort, chip: Chip, flags: u32, crypt_count: u8) {
        let mut data = [0; 20];
        data[..4].copy_from_slice(&flags.to_le_bytes());
        data[4] = crypt_count;
        data[12..16].copy_from_slice(&u32::from(chip.id()).to_le_bytes());
        reply(rom, GET_SECURITY_INFO, 0, &data);
    }

    fn command_packets(port: &mut TTYPort, opcodes: &[u8]) -> Vec<Vec<u8>> {
        port.set_timeout(Duration::from_secs(1)).unwrap();
        let mut reader = BufReader::new(port);
        let packets = opcodes
            .iter()
            .map(|&opcode| {
                let mut frame = Vec::new();
                reader.read_until(SLIP_END, &mut frame).unwrap();
                assert_eq!(frame, [SLIP_END]);
                frame.clear();
                reader.read_until(SLIP_END, &mut frame).unwrap();
                assert_eq!(frame.pop(), Some(SLIP_END));
                let packet = slip_decode(&frame).unwrap();
                assert_eq!(packet[..2], [0, opcode]);
                packet
            })
            .collect();
        assert!(reader.buffer().is_empty());
        assert_eq!(reader.get_ref().bytes_to_read().unwrap(), 0);
        packets
    }

    #[test]
    fn slip_escapes_delimiters_and_escape_bytes() {
        let packet = [1, SLIP_END, SLIP_ESCAPE, 2];
        let frame = slip_encode(&packet);
        assert_eq!(frame, [0xc0, 1, 0xdb, 0xdc, 0xdb, 0xdd, 2, 0xc0]);
        assert_eq!(slip_decode(&frame[1..frame.len() - 1]).unwrap(), packet);
    }

    #[test]
    fn slip_discards_invalid_escapes() {
        assert_eq!(slip_decode(&[1, SLIP_ESCAPE]), None);
        assert_eq!(slip_decode(&[SLIP_ESCAPE, 1]), None);
    }

    #[test]
    fn rom_identity_and_security_are_checked_before_flash_access() {
        for (chip, flags, crypt_count, error) in [
            (Chip::Esp32c3, 0, 0, "ROM reported chip ID 5"),
            (Chip::Esp32c2, SECURE_BOOT_ENABLED, 0, "Secure Boot"),
            (Chip::Esp32c2, SECURE_DOWNLOAD_ENABLED, 0, "Secure Download"),
            (Chip::Esp32c2, 0, 7, "flash encryption"),
        ] {
            let (mut rom, mut port) = TTYPort::pair().unwrap();
            reply_security_info(&mut rom, chip, flags, crypt_count);
            let flash = FlashConfig::new(Chip::Esp32c2, 2, "dio", 30).unwrap();
            let result = RomLoader::new(&mut port, Chip::Esp32c2).flash(&[1, 2, 3], flash);
            assert!(result.unwrap_err().contains(error));
            command_packets(&mut rom, &[GET_SECURITY_INFO]);
        }
    }

    #[test]
    fn unexpected_c2_flash_capacity_stops_before_spi_attach() {
        for (capacity_code, error) in [(1, "4 MiB embedded flash"), (0, "capacity code 0")] {
            let (mut rom, mut port) = TTYPort::pair().unwrap();
            reply_security_info(&mut rom, Chip::Esp32c2, 0, 0);
            reply(&mut rom, READ_REG, capacity_code << 29, &[]);
            let flash = FlashConfig::new(Chip::Esp32c2, 2, "dio", 30).unwrap();
            let result = RomLoader::new(&mut port, Chip::Esp32c2).flash(&[1, 2, 3], flash);
            assert!(result.unwrap_err().contains(error));
            let requests = command_packets(&mut rom, &[GET_SECURITY_INFO, READ_REG]);
            assert_eq!(
                requests[1][PACKET_HEADER_LEN..],
                C2_EFUSE_RD_BLK2_DATA7.to_le_bytes()
            );
        }
    }

    #[test]
    fn verified_c2_rom_writes_padded_blocks_and_checks_ascii_md5() {
        let image = b"abc";
        let expected_md5 = b"900150983cd24fb0d6963f7d28e17f72";
        let (mut rom, mut port) = TTYPort::pair().unwrap();
        reply_security_info(&mut rom, Chip::Esp32c2, 0, 3);
        reply(&mut rom, READ_REG, 2 << 29, &[]);
        for opcode in [SPI_ATTACH, SPI_SET_PARAMS, FLASH_BEGIN, FLASH_DATA] {
            reply(&mut rom, opcode, 0, &[]);
        }
        reply(&mut rom, SPI_FLASH_MD5, 0, expected_md5);

        let flash = FlashConfig::new(Chip::Esp32c2, 2, "dio", 30).unwrap();
        let requests = std::thread::scope(|scope| {
            let reader = scope.spawn(|| {
                command_packets(
                    &mut rom,
                    &[
                        GET_SECURITY_INFO,
                        READ_REG,
                        SPI_ATTACH,
                        SPI_SET_PARAMS,
                        FLASH_BEGIN,
                        FLASH_DATA,
                        SPI_FLASH_MD5,
                    ],
                )
            });
            RomLoader::new(&mut port, Chip::Esp32c2)
                .flash(image, flash)
                .unwrap();
            reader.join().unwrap()
        });
        assert_eq!(
            requests[3][PACKET_HEADER_LEN + 4..PACKET_HEADER_LEN + 8],
            (2 * MIB).to_le_bytes()
        );
        assert_eq!(
            requests[4][PACKET_HEADER_LEN..],
            words(&[3, 1, WRITE_BLOCK as u32, 0, 0])
        );
        let block = &requests[5][PACKET_HEADER_LEN + 16..];
        assert_eq!(block.len(), WRITE_BLOCK);
        assert_eq!(&block[..image.len()], image);
        assert!(block[image.len()..].iter().all(|&byte| byte == 0xff));
        assert_eq!(requests[6][PACKET_HEADER_LEN..], words(&[0, 3, 0, 0]));
    }
}
