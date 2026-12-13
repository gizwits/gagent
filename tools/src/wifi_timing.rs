//! Collect Wi-Fi Station benchmark rows from reset and UART markers.

use crate::{chip::Chip, cli::Lines, serial};
use serialport::SerialPort;
use std::fmt::Display;
use std::io::{self, BufRead, IsTerminal, Write};
use std::net::Ipv4Addr;
use std::thread;
use std::time::{Duration, Instant};

struct Options<'a> {
    samples: usize,
    ram: bool,
    wpa: bool,
    port: &'a str,
}

impl<'a> Options<'a> {
    fn parse(args: &[&'a str]) -> Result<Self, String> {
        let mut samples = 10;
        let mut ram = false;
        let mut wpa = false;
        let mut port = None;
        let mut args = args.iter().copied();
        while let Some(arg) = args.next() {
            match arg {
                "--samples" => {
                    samples = args
                        .next()
                        .and_then(|n| n.parse().ok())
                        .filter(|&n| n > 0)
                        .ok_or("--samples needs a positive integer")?;
                }
                "--ram" => ram = true,
                "--wpa" => wpa = true,
                name if !name.starts_with('-') && port.is_none() => port = Some(name),
                _ => return Err("Expected wifi-timing [--samples N] [--ram] [--wpa] PORT".into()),
            }
        }
        Ok(Self {
            samples,
            ram,
            wpa,
            port: port.ok_or("The Wi-Fi benchmark needs an explicit serial port")?,
        })
    }
}

pub(crate) fn input_line(stdin: &mut impl BufRead, min: usize, max: usize) -> Result<Vec<u8>, String> {
    let mut line = Vec::new();
    io::Read::take(stdin, (max + 2) as u64)
        .read_until(b'\n', &mut line)
        .map_err(|_| "Cannot read the private credential stream")?;
    let bytes = line
        .strip_suffix(b"\n")
        .ok_or("Expected a credential line")?;
    if !(min..=max).contains(&bytes.len()) || bytes.iter().any(|&byte| byte < 32 || byte == 127) {
        return Err("Credential length or character is invalid".into());
    }
    Ok(line)
}

pub(crate) fn field<'a>(line: &'a str, key: &str) -> Option<&'a str> {
    line.split_ascii_whitespace().find_map(|token| {
        let (name, value) = token.split_once('=')?;
        (name == key).then_some(value)
    })
}

fn number<T: std::str::FromStr>(line: &str, key: &str) -> Option<T> {
    field(line, key)?.parse().ok()
}

#[derive(Default)]
struct Sample {
    rom: bool,
    sent_us: [Option<u128>; 3],
    ready_us: Option<u128>,
    dns_us: Option<u128>,
    ram_us: Option<u128>,
    scan_us: Option<u128>,
    associated_us: Option<u128>,
    ip_us: Option<u128>,
    channel: Option<u8>,
    rssi: Option<i32>,
    lease: Option<Ipv4Addr>,
    mask: Option<Ipv4Addr>,
    resolver: Option<Ipv4Addr>,
    answer: Option<Ipv4Addr>,
    reason: Option<i32>,
    association_retries: Vec<(u16, u16)>,
    ram: [Option<u32>; 6],
    wpa: [Option<u32>; 4],
}

impl Sample {
    fn observe(&mut self, line: &str, at: u128, chip: Chip) {
        if line
            .strip_prefix("ESP-ROM:")
            .and_then(|banner| banner.split_once('-'))
            .is_some_and(|(name, _)| name == chip.name())
        {
            self.rom = true;
        } else if line == "WIFI DRIVER_READY" {
            self.ready_us.get_or_insert(at);
        } else if line.starts_with("WIFI SCAN_FOUND ") {
            self.channel = number(line, "channel");
            self.rssi = number(line, "rssi");
            self.scan_us.get_or_insert(at);
        } else if line == "WIFI ASSOCIATED" {
            self.associated_us.get_or_insert(at);
        } else if line.starts_with("WIFI IP_READY ") {
            self.lease = number(line, "addr");
            self.mask = number(line, "mask");
            self.ip_us.get_or_insert(at);
        } else if line.starts_with("WIFI DNS_OK ")
            && field(line, "port") == Some("53")
            && field(line, "name") == Some("example.com")
        {
            self.resolver = number(line, "resolver");
            self.answer = number(line, "addr");
            if self.resolver.is_some() && self.answer.is_some() {
                self.dns_us.get_or_insert(at);
            }
        } else if line.starts_with("WIFI RAM ") {
            self.ram = [
                "free_bytes",
                "largest_block",
                "heap_managed_bytes",
                "rtc_free_bytes",
                "rtc_managed_bytes",
                "probe_heap_bytes",
            ]
            .map(|key| number(line, key));
            if self.ram.iter().all(Option::is_some) {
                self.ram_us.get_or_insert(at);
            }
        } else if line.starts_with("WIFI WPA_TIMING ") {
            self.wpa = ["pbkdf2_us", "eapol_us", "calls", "hw_calls"].map(|key| number(line, key));
        } else if line.starts_with("WIFI RETRY stage=association ") {
            if let (Some(reason), Some(backoff)) =
                (number(line, "reason"), number(line, "backoff_ms"))
            {
                self.association_retries.push((reason, backoff));
            }
        } else if line.starts_with("WIFI DISCONNECTED ") || line.starts_with("WIFI FAIL ") {
            self.reason = number(line, "reason").or(self.reason);
        }
    }

    fn has_wpa_timing(&self) -> bool {
        matches!(self.wpa, [Some(_), Some(_), Some(calls), Some(hw)] if calls != 0 && hw <= calls)
    }

    fn status(&self, expect_ram: bool) -> &'static str {
        if !self.rom
            || self.sent_us.iter().any(Option::is_none)
            || self.ready_us.is_none()
            || self.channel.is_none()
            || self.associated_us.is_none()
            || self.lease.is_none()
            || self.mask.is_none()
            || (expect_ram && self.ram_us.is_none())
        {
            "incomplete_trace"
        } else {
            "pass"
        }
    }

    fn write(
        &self,
        out: &mut impl Write,
        trial: usize,
        status: &str,
        failure: &str,
    ) -> io::Result<()> {
        fn cell<T: Display>(value: Option<T>) -> String {
            value.map(|value| value.to_string()).unwrap_or_default()
        }
        write!(out, "{trial},{status},{failure},{}", self.rom)?;
        for timestamp in self
            .sent_us
            .into_iter()
            .chain([self.ready_us, self.dns_us, self.ram_us])
        {
            write!(out, ",{}", cell(timestamp))?;
        }
        write!(
            out,
            ",{},{},{},{},{},{},{},{}",
            cell(self.channel),
            cell(self.rssi),
            self.associated_us.is_some(),
            cell(self.lease),
            cell(self.mask),
            cell(self.resolver),
            cell(self.answer),
            cell(self.reason)
        )?;
        for value in self.ram {
            write!(out, ",{}", cell(value))?;
        }
        for timestamp in [self.scan_us, self.associated_us, self.ip_us] {
            write!(out, ",{}", cell(timestamp))?;
        }
        for value in self.wpa {
            write!(out, ",{}", cell(value))?;
        }
        write!(out, ",{},", self.association_retries.len())?;
        for (index, (reason, backoff)) in self.association_retries.iter().enumerate() {
            if index != 0 {
                write!(out, "|")?;
            }
            write!(out, "{reason}@{backoff}")?;
        }
        writeln!(out)?;
        out.flush()
    }
}

fn failure_stage(line: &str) -> &str {
    // Only emit known stage names. No arbitrary device output goes into the CSV.
    match field(line, "stage").unwrap_or_default() {
        stage @ ("input" | "uart" | "phy_calibration" | "init" | "driver_init"
        | "supplicant_init" | "netif" | "event_loop" | "wifi_events" | "ip_events"
        | "storage" | "mode" | "country" | "bandwidth" | "power" | "start" | "scan"
        | "scan_start" | "password" | "station_config" | "rx_callback" | "connect"
        | "association" | "dhcp_start" | "dhcp" | "station_ip" | "dns" | "ram"
        | "assert") => stage,
        _ => "other",
    }
}

fn trial(
    io: &mut (impl io::Read + Write),
    start: Instant,
    chip: Chip,
    inputs: [&[u8]; 3],
    expect_ram: bool,
    expect_wpa: bool,
) -> (Sample, &'static str, String) {
    let mut sample = Sample::default();
    let mut lines = Lines::default();
    let prompts = [
        "WIFI INPUT ssid",
        "WIFI INPUT mac_ipv4",
        "WIFI INPUT password",
    ];
    let mut next_input = 0;
    let deadline = start + Duration::from_secs(65);
    loop {
        let line = match lines.next(io, deadline) {
            Ok(Some(line)) => line,
            Ok(None) => return (sample, "timeout", String::new()),
            Err(_) => return (sample, "io_error", String::new()),
        };
        let Ok(text) = std::str::from_utf8(line.body().unwrap_or(&line.bytes)) else {
            continue;
        };
        if prompts.get(next_input) == Some(&text) {
            if io.write_all(inputs[next_input]).is_err() {
                return (sample, "io_error", String::new());
            }
            sample.sent_us[next_input] = Some(start.elapsed().as_micros());
            next_input += 1;
        }
        sample.observe(
            text,
            line.first.saturating_duration_since(start).as_micros(),
            chip,
        );
        if text.starts_with("WIFI FAIL ") {
            return (sample, "firmware_error", failure_stage(text).to_owned());
        }
        if sample.dns_us.is_some()
            && (!expect_ram || sample.ram_us.is_some())
            && (!expect_wpa || sample.has_wpa_timing())
        {
            let status = sample.status(expect_ram);
            return (sample, status, String::new());
        }
    }
}

pub fn measure(args: &[&str], chip: Chip, baud: u32) -> Result<(), String> {
    let options = Options::parse(args)?;
    let stdin = io::stdin();
    if stdin.is_terminal() {
        return Err(
            "Supply SSID and password on a private pipe with terminal echo disabled".into(),
        );
    }
    let mut stdin = stdin.lock();
    let ssid = input_line(&mut stdin, 1, 32)?;
    let password = input_line(&mut stdin, 8, 63)?;
    let mut port = serial::open(options.port, baud)?;
    port.set_timeout(Duration::from_millis(25))
        .map_err(|error| error.to_string())?;
    let mut out = io::stdout().lock();
    writeln!(
        out,
        "trial,status,failure_stage,rom,ssid_sent_us,mode_sent_us,password_sent_us,\
                   driver_ready_us,dns_ok_us,ram_us,channel,rssi_dbm,associated,lease,mask,\
                   resolver,answer,disconnect_reason,free_bytes,largest_block,heap_managed_bytes,\
                   rtc_free_bytes,rtc_managed_bytes,probe_heap_bytes,scan_found_us,associated_us,\
                   ip_ready_us,pbkdf2_us,eapol_us,pbkdf2_calls,pbkdf2_hw_calls,\
                   association_retries,association_retry_reason_at_ms"
    )
    .map_err(|error| error.to_string())?;
    for number in 1..=options.samples {
        match serial::reset_for_timing(&mut port) {
            Ok(start) => {
                let (sample, status, failure) = trial(
                    &mut port,
                    start,
                    chip,
                    [&ssid, b"dns\n", &password],
                    options.ram,
                    options.wpa,
                );
                sample.write(&mut out, number, status, &failure)
            }
            Err(_) => Sample::default().write(&mut out, number, "reset_error", ""),
        }
        .map_err(|error| error.to_string())?;
        if number < options.samples {
            thread::sleep(Duration::from_secs(1));
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    struct Uart<'a> {
        rx: Cursor<&'a [u8]>,
        tx: Vec<u8>,
    }

    impl io::Read for Uart<'_> {
        fn read(&mut self, out: &mut [u8]) -> io::Result<usize> {
            // Force markers to span reads.
            let limit = out.len().min(7);
            self.rx.read(&mut out[..limit])
        }
    }

    impl Write for Uart<'_> {
        fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
            self.tx.write(bytes)
        }

        fn flush(&mut self) -> io::Result<()> {
            Ok(())
        }
    }

    #[test]
    fn records_dns_and_ram_after_responding_to_the_three_prompts() {
        let trace = b"ESP-ROM:esp32c3-api1-20210207\r\nWIFI INPUT ssid\r\n\
            WIFI INPUT mac_ipv4\nWIFI DRIVER_READY\nWIFI SCAN_FOUND channel=6 rssi=-41\n\
            WIFI INPUT password\nWIFI RETRY stage=association reason=201 attempt=2 backoff_ms=200\n\
            WIFI RETRY stage=association reason=204 attempt=3 backoff_ms=400\nWIFI ASSOCIATED\n\
            WIFI IP_READY addr=192.0.2.4 mask=255.255.255.240\n\
            WIFI DNS_OK resolver=192.0.2.1 port=53 name=example.com addr=198.51.100.42\n\
            WIFI RAM free_bytes=70000 largest_block=60000 heap_managed_bytes=131072 \
            rtc_free_bytes=0 rtc_managed_bytes=0 probe_heap_bytes=0\n\
            WIFI WPA_TIMING pbkdf2_us=11780 eapol_us=48883 calls=1 hw_calls=1\n";
        let mut uart = Uart {
            rx: Cursor::new(trace),
            tx: Vec::new(),
        };
        let (sample, status, _) = trial(
            &mut uart,
            Instant::now(),
            Chip::Esp32c3,
            [b"fixture\n", b"dns\n", b"dummy-test\n"],
            true,
            true,
        );
        assert_eq!(status, "pass");
        assert_eq!(uart.tx, b"fixture\ndns\ndummy-test\n");
        assert!(sample.ready_us <= sample.scan_us && sample.scan_us <= sample.associated_us);
        assert!(sample.associated_us <= sample.ip_us && sample.ip_us <= sample.dns_us);
        assert!(
            sample.scan_us.is_some() && sample.associated_us.is_some() && sample.ip_us.is_some()
        );
        assert!(sample.ready_us <= sample.dns_us && sample.dns_us <= sample.ram_us);
        assert_eq!(sample.ram[0], Some(70000));
        let mut row = Vec::new();
        sample.write(&mut row, 1, status, "").unwrap();
        let row = String::from_utf8(row).unwrap();
        assert!(!row.contains("fixture") && !row.contains("dummy-test"));
        let cells: Vec<_> = row.trim_end().split(',').collect();
        assert_eq!(cells.len(), 33);
        assert_eq!(cells[24].parse::<u128>().ok(), sample.scan_us);
        assert_eq!(cells[25].parse::<u128>().ok(), sample.associated_us);
        assert_eq!(cells[26].parse::<u128>().ok(), sample.ip_us);
        assert_eq!(
            &cells[27..],
            ["11780", "48883", "1", "1", "2", "201@200|204@400"]
        );
    }

    #[test]
    fn retains_startup_marker_when_association_fails() {
        let trace = b"WIFI DRIVER_READY\nWIFI FAIL stage=association reason=204\n";
        let mut uart = Uart {
            rx: Cursor::new(trace),
            tx: Vec::new(),
        };
        let (sample, status, stage) = trial(
            &mut uart,
            Instant::now(),
            Chip::Esp32c3,
            [b"fixture\n", b"dns\n", b"dummy-test\n"],
            false,
            false,
        );
        assert_eq!((status, stage.as_str()), ("firmware_error", "association"));
        assert_eq!(sample.reason, Some(204));
        assert!(sample.ready_us.is_some() && sample.dns_us.is_none());
    }

    #[test]
    fn confirms_the_selected_rom_from_the_reset_banner() {
        let mut sample = Sample::default();
        sample.observe("ESP-ROM:esp32c3-api1-20210207", 0, Chip::Esp32c2);
        assert!(!sample.rom);
        sample.observe("ESP-ROM:esp32c2-eco4-20240515", 0, Chip::Esp32c2);
        assert!(sample.rom);
    }
}
