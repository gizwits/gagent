use std::fmt;
use std::ops::Range;
use std::str::FromStr;

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Chip {
    Esp32c2,
    Esp32c3,
}

impl Chip {
    pub const fn name(self) -> &'static str {
        match self {
            Self::Esp32c2 => "esp32c2",
            Self::Esp32c3 => "esp32c3",
        }
    }

    pub const fn id(self) -> u16 {
        match self {
            Self::Esp32c2 => 12,
            Self::Esp32c3 => 5,
        }
    }

    pub const fn image_iram(self) -> Range<u32> {
        // The two ports use the same small instruction-bus window, clear of
        // the cache reservation and the ROM's workspace on both chips.
        0x4038_0000..0x4038_4000
    }

    fn flash_freq_code(self, freq_mhz: u32) -> Result<u8, String> {
        // The same divisors encode different SPI speeds on C2 and C3.
        match (self, freq_mhz) {
            (Self::Esp32c2, 60) | (Self::Esp32c3, 80) => Ok(0xf),
            (Self::Esp32c2, 30) | (Self::Esp32c3, 40) => Ok(0),
            (Self::Esp32c2, 20) | (Self::Esp32c3, 26) => Ok(1),
            (Self::Esp32c2, 15) | (Self::Esp32c3, 20) => Ok(2),
            _ => Err(format!(
                "Unsupported SPI flash frequency for {self}: {freq_mhz} MHz"
            )),
        }
    }
}

impl fmt::Display for Chip {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(self.name())
    }
}

impl FromStr for Chip {
    type Err = String;

    fn from_str(name: &str) -> Result<Self, Self::Err> {
        match name {
            "esp32c2" => Ok(Self::Esp32c2),
            "esp32c3" => Ok(Self::Esp32c3),
            _ => Err(format!("Unknown chip {name:?}. Choose esp32c2 or esp32c3.")),
        }
    }
}

#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct FlashConfig {
    size_mib: u32,
    mode_code: u8,
    freq_mhz: u32,
}

impl FlashConfig {
    pub fn new(chip: Chip, size_mib: u32, mode: &str, freq_mhz: u32) -> Result<Self, String> {
        if !matches!(size_mib, 2 | 4) {
            return Err(format!(
                "Unsupported SPI flash size: {size_mib} MiB. Choose 2 or 4 MiB."
            ));
        }
        let mode_code = match mode {
            "qio" => 0,
            "qout" => 1,
            "dio" => 2,
            "dout" => 3,
            _ => return Err(format!("Unsupported SPI flash mode: {mode:?}")),
        };
        chip.flash_freq_code(freq_mhz)?;
        Ok(Self {
            size_mib,
            mode_code,
            freq_mhz,
        })
    }

    pub const fn size_bytes(self) -> u32 {
        self.size_mib * 1024 * 1024
    }

    pub fn image_codes(self, chip: Chip) -> Result<[u8; 2], String> {
        let size_code = self.size_mib.trailing_zeros() as u8;
        Ok([
            self.mode_code,
            (size_code << 4) | chip.flash_freq_code(self.freq_mhz)?,
        ])
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn checks_flash_geometry_for_the_selected_chip() {
        let c2 = FlashConfig::new(Chip::Esp32c2, 2, "dio", 30).unwrap();
        assert_eq!(c2.image_codes(Chip::Esp32c2).unwrap(), [2, 0x10]);
        assert_eq!(c2.size_bytes(), 2 * 1024 * 1024);
        assert!(c2.image_codes(Chip::Esp32c3).is_err());
        let c3 = FlashConfig::new(Chip::Esp32c3, 4, "dio", 40).unwrap();
        assert_eq!(c3.image_codes(Chip::Esp32c3).unwrap(), [2, 0x20]);
        assert_eq!(c3.size_bytes(), 4 * 1024 * 1024);
        assert!(FlashConfig::new(Chip::Esp32c2, 4, "dio", 40).is_err());
        assert!(FlashConfig::new(Chip::Esp32c2, 3, "dio", 30).is_err());
        assert!(FlashConfig::new(Chip::Esp32c2, 8, "dio", 30).is_err());
        assert!(FlashConfig::new(Chip::Esp32c2, 2, "other", 30).is_err());
    }
}
