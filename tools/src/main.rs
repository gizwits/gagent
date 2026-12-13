mod chip;
mod cli;
mod i2c_sim;
mod image;
mod rom;
mod serial;
mod stress;
mod timing;
mod wifi_ap;
mod wifi_timing;

use std::env;
use std::fs;
use std::io::{self, Read, Write};
use std::path::Path;
use std::process::ExitCode;
use std::time::Duration;

use chip::{Chip, FlashConfig};
use rom::RomLoader;
use serialport::{ClearBuffer, SerialPort, TTYPort};

const USAGE: &str = "Usage (target options go before the command):
  --chip esp32c2|esp32c3
  --flash-size-mib 2|4  --flash-mode MODE  --flash-freq-mhz MHZ
  --download-baud BAUD  --console-baud BAUD

  c3tool ports
  c3tool pack ELF IMAGE
  c3tool probe [--manual] [PORT]
  c3tool flash [--manual] [PORT] IMAGE
  c3tool run [--manual] [PORT] IMAGE
  c3tool monitor [PORT]
  c3tool console [PORT]
  c3tool cli-check --board BOARD [PORT | --socket PATH [--concurrent]]
  c3tool uart-stress --load idle|25|60|90|burst [--seconds N] (PORT | --socket PATH)
  c3tool timing [--periodic] [--startup N] [--intervals N] [PORT]
  c3tool wifi-ap-serial [--no-reset] PORT
  c3tool wifi-ap-timing [--samples N] [--ram] [--hold-last] PORT
  c3tool wifi-ap-verify BOARD_LOG IPHONE_LOG
  c3tool wifi-ap-client WIFI_INTERFACE
  c3tool wifi-timing [--samples N] [--ram] [--wpa] PORT
  c3tool simulate-i2c ESP_EMU IMAGE";

struct TargetOptions<'a> {
    chip: Chip,
    flash_size_mib: Option<u32>,
    flash_mode: &'a str,
    flash_freq_mhz: Option<u32>,
    download_baud: u32,
    console_baud: u32,
}

impl<'a> TargetOptions<'a> {
    fn parse(mut args: &'a [&'a str]) -> Result<(Self, &'a [&'a str]), String> {
        let mut options = Self {
            chip: Chip::Esp32c3,
            flash_size_mib: None,
            flash_mode: "dio",
            flash_freq_mhz: None,
            download_baud: serial::DEFAULT_BAUD,
            console_baud: serial::DEFAULT_BAUD,
        };
        while let [option, ..] = args {
            let parse_value = |value: &str| {
                value
                    .parse::<u32>()
                    .ok()
                    .filter(|&value| value > 0)
                    .ok_or_else(|| format!("{option} requires a positive integer"))
            };
            let value = match *option {
                "--chip" | "--flash-size-mib" | "--flash-mode" | "--flash-freq-mhz"
                | "--download-baud" | "--console-baud" => args
                    .get(1)
                    .copied()
                    .filter(|value| !value.starts_with('-'))
                    .ok_or_else(|| format!("{option} requires a value"))?,
                _ => break,
            };
            match *option {
                "--chip" => options.chip = value.parse()?,
                "--flash-size-mib" => options.flash_size_mib = Some(parse_value(value)?),
                "--flash-mode" => options.flash_mode = value,
                "--flash-freq-mhz" => options.flash_freq_mhz = Some(parse_value(value)?),
                "--download-baud" => options.download_baud = parse_value(value)?,
                "--console-baud" => options.console_baud = parse_value(value)?,
                _ => unreachable!(),
            }
            args = &args[2..];
        }
        Ok((options, args))
    }

    fn flash_config(&self) -> Result<FlashConfig, String> {
        let (size, freq) = match self.chip {
            Chip::Esp32c2 => (
                self.flash_size_mib
                    .ok_or("ESP32-C2 requires --flash-size-mib 2 or 4")?,
                self.flash_freq_mhz.unwrap_or(30),
            ),
            Chip::Esp32c3 => (
                self.flash_size_mib.unwrap_or(4),
                self.flash_freq_mhz.unwrap_or(40),
            ),
        };
        FlashConfig::new(self.chip, size, self.flash_mode, freq)
    }
}

fn select_port(ports: &[String], detect: Option<&TargetOptions<'_>>) -> Result<String, String> {
    match ports {
        [] => return Err("No USB serial port found. Run 'make ports' or set PORT.".into()),
        [port] => return Ok(port.clone()),
        _ => {}
    }
    let Some(target) = detect else {
        return Err(format!(
            "Multiple USB serial ports found: {}. Set PORT to select one.",
            ports.join(", ")
        ));
    };

    // With several devices connected, probe ones already in ROM mode before
    // using modem signals to reset any particular USB device.
    let mut matches = Vec::new();
    for port in ports {
        if let Ok(mut tty) = serial::open(port, target.download_baud) {
            let mut loader = RomLoader::new(&mut tty, target.chip);
            if loader.sync(2).is_ok() && loader.chip_id() == Ok(u32::from(target.chip.id())) {
                matches.push(port);
            }
        }
    }
    match matches.as_slice() {
        [port] => Ok((*port).clone()),
        [] => Err(format!(
            "Multiple USB ports, with no {} ROM response: {}. Set PORT to select the board.",
            target.chip.name(),
            ports.join(", ")
        )),
        _ => Err(format!(
            "Multiple {} ROMs responded: {}. Set PORT to select the board.",
            target.chip.name(),
            matches
                .into_iter()
                .map(String::as_str)
                .collect::<Vec<_>>()
                .join(", ")
        )),
    }
}

fn load_file(path: &str) -> Result<Vec<u8>, String> {
    if !Path::new(path).is_file() {
        return Err(format!("Expected a file at {path}"));
    }
    fs::read(path).map_err(|err| format!("Cannot read {path}: {err}"))
}

fn pack(elf_path: &str, image_path: &str, target: &TargetOptions<'_>) -> Result<(), String> {
    let image = image::pack_image(&load_file(elf_path)?, target.chip, target.flash_config()?)?;
    fs::write(image_path, &image).map_err(|err| format!("Cannot write {image_path}: {err}"))?;
    println!("{image_path}: {} bytes", image.len());
    Ok(())
}

fn download_port(
    port: Option<&str>,
    manual: bool,
    target: &TargetOptions<'_>,
) -> Result<(String, TTYPort), String> {
    let port = match port {
        Some(port) => port.to_owned(),
        None => select_port(&serial::usb_ports()?, Some(target))?,
    };
    let mut tty = serial::open(&port, target.download_baud)?;
    if manual {
        println!("Waiting for the ROM on {port}. Hold BOOT, tap RESET, then release BOOT.");
    } else {
        println!(
            "Entering {} download mode on {port} via DTR/RTS",
            target.chip.name()
        );
        serial::enter_download(&mut tty)
            .map_err(|err| format!("{err}. For push-button download, use MANUAL=1 or --manual."))?;
    }
    Ok((port, tty))
}

fn sync_to_rom(loader: &mut RomLoader<'_>, manual: bool) -> Result<(), String> {
    loader.sync(if manual { 40 } else { 12 }).map_err(|err| {
        if manual {
            err
        } else {
            format!("{err}. If auto-reset is unavailable, use MANUAL=1 or --manual.")
        }
    })
}

fn probe(port: Option<&str>, manual: bool, target: &TargetOptions<'_>) -> Result<(), String> {
    let (port, mut tty) = download_port(port, manual, target)?;
    let mut loader = RomLoader::new(&mut tty, target.chip);
    let result = (|| {
        sync_to_rom(&mut loader, manual)?;
        let chip_id = loader.chip_id()?;
        if chip_id != u32::from(target.chip.id()) {
            return Err(format!(
                "ROM chip ID {chip_id} does not match {}",
                target.chip.name()
            ));
        }
        println!("{port}: {} ROM chip ID {chip_id}", target.chip.name());
        if target.chip == Chip::Esp32c2 {
            println!(
                "Embedded SPI flash: {} MiB",
                loader.flash_size()? / (1024 * 1024)
            );
        }
        Ok(())
    })();
    if manual {
        println!("Press RESET with BOOT released to return to Flash boot.");
        result
    } else {
        let reset = serial::reset_to_flash(&mut tty);
        result.and(reset)
    }
}

fn flash(
    port: Option<&str>,
    image_path: &str,
    manual: bool,
    monitor_after: bool,
    target: &TargetOptions<'_>,
) -> Result<(), String> {
    let config = target.flash_config()?;
    let image = load_file(image_path)?;
    image::check_image(&image, target.chip, config)?;
    let (port_name, mut tty) = download_port(port, manual, target)?;
    let mut loader = RomLoader::new(&mut tty, target.chip);
    sync_to_rom(&mut loader, manual)?;
    loader.flash(&image, config)?;
    println!("Flash MD5 verified.");

    if monitor_after {
        if target.console_baud != target.download_baud {
            serial::set_baud_rate(&mut tty, &port_name, target.console_baud)
                .map_err(|err| format!("Firmware written and verified, but {err}"))?;
        }
        // Drop any leftover ROM packets before reset. After reset, leave the
        // input untouched so the same handle can capture the first boot bytes.
        tty.clear(ClearBuffer::Input).map_err(|err| {
            format!("Firmware written and verified, but cannot clear {port_name}: {err}")
        })?;
    }
    if manual {
        println!("Press RESET with BOOT released to run the firmware.");
    } else {
        serial::reset_to_flash(&mut tty)
            .map_err(|err| format!("Firmware written and verified, but reset failed: {err}"))?;
        println!("Reset to run the firmware.");
    }
    if monitor_after {
        monitor(&mut tty, &port_name, target.console_baud)?;
    }
    Ok(())
}

fn monitor(tty: &mut TTYPort, port: &str, baud: u32) -> Result<(), String> {
    tty.set_timeout(Duration::from_millis(250))
        .map_err(|err| format!("Cannot configure monitor on {port}: {err}"))?;
    let mut out = io::stdout().lock();
    eprintln!("Monitoring {port} at {baud} 8N1. Ctrl-C to exit.");
    let mut buffer = [0; 4096];
    loop {
        match tty.read(&mut buffer) {
            Ok(0) => return Err(format!("Serial port disconnected: {port}")),
            Ok(size) => out
                .write_all(&buffer[..size])
                .and_then(|()| out.flush())
                .map_err(|err| format!("Cannot print serial output: {err}"))?,
            Err(err)
                if matches!(
                    err.kind(),
                    io::ErrorKind::TimedOut
                        | io::ErrorKind::Interrupted
                        | io::ErrorKind::WouldBlock
                ) => {}
            Err(err) => return Err(format!("Cannot read {port}: {err}")),
        }
    }
}

fn manual_args<'a>(args: &'a [&'a str]) -> (bool, &'a [&'a str]) {
    match args {
        ["--manual", args @ ..] => (true, args),
        args => (false, args),
    }
}

fn run(args: &[&str]) -> Result<(), String> {
    let (target, args) = TargetOptions::parse(args)?;
    match args {
        [] | ["--help" | "-h"] => println!("{USAGE}"),
        ["ports"] => {
            for port in serial::list_ports()? {
                println!("{port}");
            }
        }
        ["pack", elf, output] => pack(elf, output, &target)?,
        ["simulate-i2c", emulator, image] => i2c_sim::run(emulator, image)?,
        ["probe", rest @ ..] => {
            let (manual, args) = manual_args(rest);
            match args {
                [] => probe(None, manual, &target)?,
                [port] => probe(Some(port), manual, &target)?,
                _ => return Err(USAGE.into()),
            }
        }
        [command @ ("flash" | "run"), rest @ ..] => {
            let (manual, args) = manual_args(rest);
            let (port, image) = match args {
                [image] => (None, *image),
                [port, image] => (Some(*port), *image),
                _ => return Err(USAGE.into()),
            };
            flash(port, image, manual, *command == "run", &target)?;
        }
        [command @ ("monitor" | "console"), rest @ ..] => {
            let port = match rest {
                [] => select_port(&serial::usb_ports()?, None)?,
                [port] => (*port).to_owned(),
                _ => return Err(USAGE.into()),
            };
            let mut tty = serial::open(&port, target.console_baud)?;
            if *command == "console" {
                cli::console(&mut tty, &port, target.console_baud)?;
            } else {
                monitor(&mut tty, &port, target.console_baud)?;
            }
        }
        ["cli-check", "--board", board, rest @ ..] => match rest {
            ["--socket", path] => cli::check_socket(path, board, &target, false)?,
            ["--socket", path, "--concurrent"] => cli::check_socket(path, board, &target, true)?,
            [] => cli::check_serial(&select_port(&serial::usb_ports()?, None)?, board, &target)?,
            [port] if !port.starts_with('-') => cli::check_serial(port, board, &target)?,
            _ => return Err(USAGE.into()),
        },
        ["uart-stress", rest @ ..] => stress::run(rest, &target)?,
        ["timing", rest @ ..] => {
            let options = timing::Options::parse(rest)?;
            let port = match options.port {
                Some(port) => port.to_owned(),
                None => select_port(&serial::usb_ports()?, None)?,
            };
            timing::measure(&port, target.console_baud, &options)?;
        }
        ["wifi-ap-serial", rest @ ..] => {
            wifi_ap::capture(rest, target.chip, target.console_baud)?;
        }
        ["wifi-ap-timing", rest @ ..] => {
            wifi_ap::measure(rest, target.chip, target.console_baud)?;
        }
        ["wifi-ap-verify", board, iphone] => wifi_ap::verify(board, iphone, target.chip)?,
        ["wifi-ap-client", interface] => wifi_ap::client(interface)?,
        ["wifi-timing", rest @ ..] => wifi_timing::measure(rest, target.chip, target.console_baud)?,
        _ => return Err(USAGE.into()),
    }
    Ok(())
}

fn main() -> ExitCode {
    let args: Vec<_> = env::args().skip(1).collect();
    let args: Vec<_> = args.iter().map(String::as_str).collect();
    match run(&args) {
        Ok(()) => ExitCode::SUCCESS,
        Err(err) => {
            eprintln!("Error: {err}");
            ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests {
    use super::select_port;

    #[test]
    fn monitor_requires_a_unique_usb_port() {
        let ports = ["/dev/cu.usbserial-A".into(), "/dev/cu.usbserial-B".into()];
        assert!(select_port(&[], None).unwrap_err().contains("No USB"));
        assert_eq!(select_port(&ports[..1], None).unwrap(), ports[0]);
        let error = select_port(&ports, None).unwrap_err();
        assert!(error.contains(&ports.join(", ")));
        assert!(error.contains("Set PORT"));
    }
}
