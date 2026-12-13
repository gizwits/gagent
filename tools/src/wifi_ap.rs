//! Collect a redacted SoftAP boot trace and verify the client-side UDP echo.

use crate::{
    chip::Chip,
    cli, serial,
    wifi_timing::{field, input_line},
};
use serialport::SerialPort;
use std::io::{self, IsTerminal, Write};
#[cfg(any(target_os = "macos", test))]
use std::net::SocketAddr;
#[cfg(target_os = "macos")]
use std::net::UdpSocket;
use std::net::{Ipv4Addr, SocketAddrV4};
use std::thread;
use std::time::{Duration, Instant};

const AP: Ipv4Addr = Ipv4Addr::new(192, 168, 4, 1);
const SUBNET_MASK: Ipv4Addr = Ipv4Addr::new(255, 255, 255, 0);
const PORT: u16 = 45550;
const NONCE_LEN: usize = 16;
const RAM_FIELDS: [&str; 6] = [
    "free_bytes",
    "largest_block",
    "heap_managed_bytes",
    "rtc_free_bytes",
    "rtc_managed_bytes",
    "probe_heap_bytes",
];

fn ssid(chip: Chip) -> &'static str {
    match chip {
        Chip::Esp32c2 => "GAgents-C2-AP",
        Chip::Esp32c3 => "GAgents-C3-AP",
    }
}

fn rom_matches(banner: &str, chip: Chip) -> bool {
    match chip {
        Chip::Esp32c2 => banner.starts_with("esp32c2-eco4-"),
        Chip::Esp32c3 => banner.starts_with("esp32c3-"),
    }
}

fn rom_marker(chip: Chip) -> String {
    match chip {
        Chip::Esp32c2 => "WIFI AP_ROM chip=esp32c2 revision=eco4".into(),
        Chip::Esp32c3 => "WIFI AP_ROM chip=esp32c3".into(),
    }
}

fn client_address(ip: Ipv4Addr) -> bool {
    let [a, b, c, d] = ip.octets();
    [a, b, c] == [192, 168, 4] && (2..=254).contains(&d)
}

fn address(line: &str, key: &str) -> Option<Ipv4Addr> {
    field(line, key)?.parse().ok()
}

fn ready_marker(line: &str, chip: Chip) -> bool {
    field(line, "ssid") == Some(ssid(chip))
        && field(line, "channel") == Some("6")
        && address(line, "addr") == Some(AP)
        && address(line, "mask") == Some(SUBNET_MASK)
}

fn bssid(line: &str) -> Option<String> {
    let value = field(line, "bssid")?;
    let valid = value.len() == 17
        && value
            .split(':')
            .all(|octet| octet.len() == 2 && octet.bytes().all(|byte| byte.is_ascii_hexdigit()));
    valid.then(|| value.to_ascii_lowercase())
}

#[derive(Debug, PartialEq, Eq)]
struct Datagram {
    client: SocketAddrV4,
    nonce: String,
}

fn datagram(line: &str, key: &str) -> Option<Datagram> {
    let client: SocketAddrV4 = field(line, key)?.parse().ok()?;
    let nonce = field(line, "nonce")?;
    if client.port() == 0
        || field(line, "bytes")?.parse::<usize>().ok()? != NONCE_LEN
        || nonce.len() != NONCE_LEN * 2
        || !nonce.bytes().all(|byte| byte.is_ascii_hexdigit())
    {
        return None;
    }
    Some(Datagram {
        client,
        nonce: nonce.to_ascii_lowercase(),
    })
}

#[derive(Default)]
struct Trace {
    rom: bool,
    prompted: bool,
    bssid: Option<String>,
    ready: bool,
    connected: bool,
    lease: Option<Ipv4Addr>,
    udp: Option<Datagram>,
}

impl Trace {
    fn observe(&mut self, text: &str, chip: Chip) -> Option<String> {
        let marker = text.strip_prefix("WIFI ")?;
        let event = marker.split_ascii_whitespace().next()?;
        let ssid = ssid(chip);
        let line = match event {
            "AP_BSSID" if self.prompted && !self.ready => {
                let addr = bssid(marker)?;
                let line = format!("WIFI AP_BSSID bssid={addr}");
                self.bssid = Some(addr);
                line
            }
            "AP_READY"
                if self.prompted
                    && (chip != Chip::Esp32c2 || self.bssid.is_some())
                    && ready_marker(marker, chip) =>
            {
                self.ready = true;
                self.connected = false;
                self.lease = None;
                self.udp = None;
                format!("WIFI AP_READY ssid={ssid} channel=6 addr={AP} mask={SUBNET_MASK}")
            }
            "AP_CLIENT_CONNECTED" if self.ready => {
                self.connected = true;
                self.lease = None;
                self.udp = None;
                "WIFI AP_CLIENT_CONNECTED".into()
            }
            "AP_CLIENT_DISCONNECTED" if self.ready => {
                self.connected = false;
                self.lease = None;
                self.udp = None;
                "WIFI AP_CLIENT_DISCONNECTED".into()
            }
            "AP_LEASE" if self.connected => {
                let addr = address(marker, "addr").filter(|&ip| client_address(ip))?;
                self.lease = Some(addr);
                self.udp = None;
                format!("WIFI AP_LEASE addr={addr}")
            }
            "AP_UDP_OK" if self.connected && self.rom => {
                let udp =
                    datagram(marker, "peer").filter(|udp| Some(*udp.client.ip()) == self.lease)?;
                let line = format!(
                    "WIFI AP_UDP_OK peer={} bytes={NONCE_LEN} nonce={}",
                    udp.client, udp.nonce
                );
                self.udp = Some(udp);
                line
            }
            _ => return None,
        };
        Some(line)
    }
}

fn capture_trace(
    uart: &mut (impl io::Read + Write),
    output: &mut impl Write,
    password: &[u8],
    chip: Chip,
    deadline: Instant,
) -> io::Result<()> {
    let mut trace = Trace::default();
    let mut lines = cli::Lines::default();
    while let Some(line) = lines.next(uart, deadline)? {
        let bytes = line.body().unwrap_or(&line.bytes);
        if password.strip_suffix(b"\n") == Some(bytes) {
            continue;
        }
        let Ok(text) = std::str::from_utf8(bytes) else {
            continue;
        };
        if let Some(banner) = text.strip_prefix("ESP-ROM:") {
            if !rom_matches(banner, chip) {
                return Err(io::Error::other(format!(
                    "UART ROM banner does not match {chip}"
                )));
            }
            trace = Trace {
                rom: true,
                ..Trace::default()
            };
            writeln!(output, "{}", rom_marker(chip))?;
        } else if text == "WIFI AP_INPUT password" && trace.rom && !trace.prompted {
            uart.write_all(password)?;
            uart.flush()?;
            trace.prompted = true;
            writeln!(output, "WIFI AP_PASSWORD_SENT")?;
        } else if let Some(line) = trace.observe(text, chip) {
            writeln!(output, "{line}")?;
            output.flush()?;
            if trace.udp.is_some() {
                return Ok(());
            }
        } else if (text.starts_with("WIFI AP_FAIL ") || text.starts_with("WIFI FAIL "))
            && !bytes
                .windows(password.len() - 1)
                .any(|part| part == &password[..password.len() - 1])
        {
            let stage = field(text, "stage")
                .filter(|value| {
                    value.len() <= 32 && value.bytes().all(|b| b.is_ascii_lowercase() || b == b'_')
                })
                .unwrap_or("other");
            let code = field(text, "code").and_then(|value| value.parse::<i32>().ok());
            writeln!(
                output,
                "WIFI AP_FAIL stage={stage} code={}",
                code.map_or_else(|| "-".into(), |n| n.to_string())
            )?;
            output.flush()?;
            return Err(io::Error::other("SoftAP firmware reported a failure"));
        }
        output.flush()?;
    }
    Err(io::Error::new(
        io::ErrorKind::TimedOut,
        format!("Timed out waiting for the complete {chip} SoftAP trace"),
    ))
}

pub fn capture(args: &[&str], chip: Chip, baud: u32) -> Result<(), String> {
    let (port, reset) = match args {
        [port] if !port.starts_with('-') => (*port, true),
        ["--no-reset", port] if !port.starts_with('-') => (*port, false),
        _ => return Err("Expected wifi-ap-serial [--no-reset] PORT".into()),
    };
    if chip == Chip::Esp32c2 && baud != 74880 {
        return Err("ESP32-C2 SoftAP capture requires --console-baud 74880".into());
    }
    let stdin = io::stdin();
    if stdin.is_terminal() {
        return Err(
            "Supply one password line on a private pipe with terminal echo disabled".into(),
        );
    }
    let mut password = input_line(&mut stdin.lock(), 8, 63)?;
    let result = (|| {
        if !password.is_ascii() {
            return Err("The SoftAP password must be printable ASCII".into());
        }
        let mut uart = serial::open(port, baud)?;
        uart.set_timeout(Duration::from_millis(25))
            .map_err(|err| err.to_string())?;
        if reset {
            serial::reset_for_timing(&mut uart)?;
        } else {
            eprintln!("SoftAP serial capture is open. Release EN to boot the board.");
        }
        capture_trace(
            &mut uart,
            &mut io::stdout().lock(),
            &password,
            chip,
            Instant::now() + Duration::from_secs(240),
        )
        .map_err(|error| error.to_string())
    })();
    password.fill(0);
    result
}

struct TimingOptions<'a> {
    samples: usize,
    ram: bool,
    hold_last: bool,
    port: &'a str,
}

impl<'a> TimingOptions<'a> {
    fn parse(args: &[&'a str]) -> Result<Self, String> {
        let mut samples = 10;
        let mut ram = false;
        let mut hold_last = false;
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
                "--hold-last" => hold_last = true,
                name if !name.starts_with('-') && port.is_none() => port = Some(name),
                _ => {
                    return Err(
                        "Expected wifi-ap-timing [--samples N] [--ram] [--hold-last] PORT".into(),
                    );
                }
            }
        }
        Ok(Self {
            samples,
            ram,
            hold_last,
            port: port.ok_or("The SoftAP benchmark needs an explicit serial port")?,
        })
    }
}

#[derive(Default)]
struct TimingSample {
    rom: bool,
    password_sent_us: Option<u128>,
    ap_ready_us: Option<u128>,
    ram: Option<(u128, [u32; 6])>,
}

impl TimingSample {
    fn waiting_for(&self) -> &'static str {
        if !self.rom {
            "rom"
        } else if self.password_sent_us.is_none() {
            "password"
        } else if self.ap_ready_us.is_none() {
            "ap_ready"
        } else {
            "ram"
        }
    }

    fn write(
        &self,
        out: &mut impl Write,
        trial: usize,
        (status, failure_stage): (&str, &str),
    ) -> io::Result<()> {
        fn cell<T: std::fmt::Display>(value: Option<T>) -> String {
            value.map(|value| value.to_string()).unwrap_or_default()
        }

        write!(out, "{trial},{status},{failure_stage},{}", self.rom)?;
        for timestamp in [
            self.password_sent_us,
            self.ap_ready_us,
            self.ram.map(|(at, _)| at),
        ] {
            write!(out, ",{}", cell(timestamp))?;
        }
        for index in 0..RAM_FIELDS.len() {
            write!(out, ",{}", cell(self.ram.map(|(_, values)| values[index])))?;
        }
        writeln!(out)?;
        out.flush()
    }
}

fn ram_fields(line: &str) -> Option<[u32; 6]> {
    let mut result = [0; 6];
    for (value, key) in result.iter_mut().zip(RAM_FIELDS) {
        *value = field(line, key)?.parse().ok()?;
    }
    let [free, largest, managed, rtc_free, rtc_managed, probe] = result;
    (managed != 0 && largest <= free && free <= managed && rtc_free <= rtc_managed && probe == 0)
        .then_some(result)
}

fn ap_failure_stage(line: &str) -> &'static str {
    match field(line, "stage").unwrap_or_default() {
        "uart" => "uart",
        "password" | "password_timeout" => "password",
        "ap_driver_init" | "init" => "driver_init",
        "ap_auth_init" => "auth_init",
        "ap_storage" | "storage" | "ap_mode" | "mode" | "ap_country" | "country"
        | "ap_bandwidth" | "bandwidth" | "ap_config" => "ap_config",
        "ap_bssid" | "bssid" | "ap_mac" | "netif_mac" | "bssid_mismatch" => "bssid",
        "ap_start" | "start" | "start_timeout" | "ap_start_timeout" | "stopped" => "ap_start",
        "netif" | "network" | "ap_ip" | "dhcp_status" | "netif_ready" => "network",
        "udp_socket" | "udp_bind" | "udp_send" | "udp_receive" => "udp",
        "ram" => "ram",
        _ => "other",
    }
}

fn timing_trial(
    uart: &mut (impl io::Read + Write),
    lines: &mut cli::Lines,
    start: Instant,
    chip: Chip,
    password: &[u8],
    expect_ram: bool,
) -> (TimingSample, (&'static str, &'static str)) {
    let mut sample = TimingSample::default();
    let deadline = start + Duration::from_secs(65);
    loop {
        let line = match lines.next(uart, deadline) {
            Ok(Some(line)) => line,
            result => {
                let stage = sample.waiting_for();
                let status = if result.is_err() {
                    "io_error"
                } else {
                    "timeout"
                };
                return (sample, (status, stage));
            }
        };
        let bytes = line.body().unwrap_or(&line.bytes);
        if password.strip_suffix(b"\n") == Some(bytes) {
            continue;
        }
        let Ok(text) = std::str::from_utf8(bytes) else {
            continue;
        };
        if let Some(banner) = text.strip_prefix("ESP-ROM:") {
            if sample.rom || !rom_matches(banner, chip) {
                return (sample, ("incomplete_trace", "rom"));
            }
            sample.rom = true;
        }
        if !sample.rom {
            continue;
        }
        let at = line.first.saturating_duration_since(start).as_micros();
        match text {
            "WIFI AP_INPUT password" => {
                if sample.password_sent_us.is_some() {
                    return (sample, ("incomplete_trace", "password"));
                }
                if uart.write_all(password).is_err() {
                    return (sample, ("io_error", "password"));
                }
                sample.password_sent_us = Some(start.elapsed().as_micros());
            }
            line if line.starts_with("WIFI AP_READY ") => {
                if sample.password_sent_us.is_none()
                    || sample.ap_ready_us.is_some()
                    || !ready_marker(line, chip)
                {
                    return (sample, ("incomplete_trace", "ap_ready"));
                }
                sample.ap_ready_us = Some(at);
                if !expect_ram {
                    return (sample, ("pass", ""));
                }
            }
            line if line.starts_with("WIFI AP_RAM ") && expect_ram => {
                if let Some(values) = ram_fields(line).filter(|_| sample.ap_ready_us.is_some()) {
                    sample.ram = Some((at, values));
                    return (sample, ("pass", ""));
                }
                return (sample, ("incomplete_trace", "ram"));
            }
            line if line.starts_with("WIFI AP_FAIL ") || line.starts_with("WIFI FAIL ") => {
                return (sample, ("firmware_error", ap_failure_stage(line)));
            }
            line if expect_ram
                && (line == "WIFI AP_CLIENT_CONNECTED"
                    || line.starts_with("WIFI AP_CLIENT_CONNECTED ")
                    || line.starts_with("WIFI AP_LEASE ")
                    || line.starts_with("WIFI AP_UDP_OK ")) =>
            {
                return (sample, ("incomplete_trace", "client_connected"));
            }
            _ => {}
        }
    }
}

fn hold_for_client(
    uart: &mut impl io::Read,
    lines: &mut cli::Lines,
    chip: Chip,
) -> Result<(), String> {
    let mut trace = Trace {
        rom: true,
        ready: true,
        ..Trace::default()
    };
    eprintln!("Final SoftAP sample passed. Connect a client now and send the UDP echo.");
    let deadline = Instant::now() + Duration::from_secs(240);
    while let Some(line) = lines.next(uart, deadline).map_err(|err| err.to_string())? {
        let Ok(text) = std::str::from_utf8(line.body().unwrap_or(&line.bytes)) else {
            continue;
        };
        if text.starts_with("ESP-ROM:") {
            return Err("The board reset while waiting for a SoftAP client".into());
        }
        if let Some(event) = trace.observe(text, chip) {
            eprintln!("{event}");
            if trace.udp.is_some() {
                return Ok(());
            }
        }
    }
    Err("Timed out waiting for the SoftAP client UDP echo".into())
}

pub fn measure(args: &[&str], chip: Chip, baud: u32) -> Result<(), String> {
    let options = TimingOptions::parse(args)?;
    if chip == Chip::Esp32c2 && baud != 74880 {
        return Err("ESP32-C2 SoftAP timing requires --console-baud 74880".into());
    }
    let stdin = io::stdin();
    if stdin.is_terminal() {
        return Err(
            "Supply one password line on a private pipe with terminal echo disabled".into(),
        );
    }
    let mut password = input_line(&mut stdin.lock(), 8, 63)?;
    let result = (|| {
        if !password.is_ascii() {
            return Err("The SoftAP password must be printable ASCII".into());
        }
        let mut uart = serial::open(options.port, baud)?;
        uart.set_timeout(Duration::from_millis(25))
            .map_err(|err| err.to_string())?;
        let mut out = io::stdout().lock();
        writeln!(
            out,
            "trial,status,failure_stage,rom,password_sent_us,ap_ready_us,ram_us,{}",
            RAM_FIELDS.join(",")
        )
        .map_err(|err| err.to_string())?;
        for number in 1..=options.samples {
            let mut lines = cli::Lines::default();
            let (sample, outcome) = match serial::reset_for_timing(&mut uart) {
                Ok(start) => {
                    timing_trial(&mut uart, &mut lines, start, chip, &password, options.ram)
                }
                Err(_) => (TimingSample::default(), ("reset_error", "reset")),
            };
            sample
                .write(&mut out, number, outcome)
                .map_err(|err| err.to_string())?;
            if number < options.samples {
                thread::sleep(Duration::from_secs(1));
            } else if options.hold_last {
                if outcome.0 != "pass" {
                    return Err("The final SoftAP trial did not pass".into());
                }
                hold_for_client(&mut uart, &mut lines, chip)?;
            }
        }
        Ok(())
    })();
    password.fill(0);
    result
}

fn phone_marker<'a>(log: &'a str, marker: &str) -> Result<(usize, &'a str), String> {
    let mut matches = log
        .lines()
        .enumerate()
        .filter(|(_, line)| line.starts_with(marker));
    let Some(entry) = matches.next() else {
        return Err(format!("Missing {} in the iPhone log", marker.trim_end()));
    };
    if matches.next().is_some() {
        return Err(format!("Repeated {} in the iPhone log", marker.trim_end()));
    }
    Ok(entry)
}

fn verify_round(board: &str, phone: &str, chip: Chip) -> Result<Datagram, String> {
    let mut trace = Trace::default();
    let rom = rom_marker(chip);
    for line in board.lines() {
        if line.starts_with("WIFI AP_ROM ") {
            if trace.rom || line != rom {
                return Err("Expected one board boot with the selected ROM".into());
            }
            trace.rom = true;
        } else if line == "WIFI AP_PASSWORD_SENT" && trace.rom {
            if trace.prompted {
                return Err("Repeated board password prompt in one boot".into());
            }
            trace.prompted = true;
        } else if line.starts_with("WIFI AP_FAIL ") {
            return Err("The board trace reported a failure".into());
        } else {
            trace.observe(line, chip);
        }
    }
    let board_udp = trace
        .udp
        .ok_or("Missing the ordered board boot, association, lease and UDP echo proof")?;
    let (join_index, join) = phone_marker(phone, "WIFI AP_IPHONE_JOIN ")?;
    let (reply_index, reply) = phone_marker(phone, "WIFI AP_IPHONE_UDP_REPLY ")?;
    if field(join, "ssid") != Some(ssid(chip))
        || address(join, "addr") != trace.lease
        || address(join, "mask") != Some(SUBNET_MASK)
        || address(join, "router") != Some(AP)
        || join_index >= reply_index
    {
        return Err("The iPhone join and IPv4 settings must match the board's new lease".into());
    }
    if trace.bssid != bssid(join) {
        return Err("iPhone Wi-Fi BSSID must match the board AP BSSID".into());
    }
    let peer = SocketAddrV4::new(AP, PORT);
    if field(reply, "peer").and_then(|peer| peer.parse().ok()) != Some(peer)
        || datagram(reply, "local").as_ref() != Some(&board_udp)
    {
        return Err("The iPhone UDP source, peer or full nonce differs from the board echo".into());
    }
    Ok(board_udp)
}

pub fn verify(board: &str, phone: &str, chip: Chip) -> Result<(), String> {
    let board = std::fs::read_to_string(board).map_err(|err| format!("Read board log: {err}"))?;
    let phone = std::fs::read_to_string(phone).map_err(|err| format!("Read iPhone log: {err}"))?;
    let udp = verify_round(&board, &phone, chip)?;
    println!(
        "WIFI AP_IPHONE_VERIFIED chip={chip} local={} bytes={NONCE_LEN} nonce={}",
        udp.client, udp.nonce
    );
    Ok(())
}

#[cfg(any(target_os = "macos", test))]
#[derive(Debug, PartialEq, Eq)]
struct Lease {
    addr: Ipv4Addr,
    xid: u32,
    seconds: u32,
}

#[cfg(any(target_os = "macos", test))]
fn lease(packet: &str, interface_ip: Ipv4Addr) -> Option<Lease> {
    let value = |key: &str| {
        packet.lines().find_map(|line| {
            let (name, value) = line.trim().split_once(['=', ':'])?;
            (name.split_ascii_whitespace().next()? == key).then(|| value.trim())
        })
    };
    let addr = value("yiaddr")?.parse().ok()?;
    let number = |key| {
        let value = value(key)?;
        match value.strip_prefix("0x") {
            Some(hex) => u32::from_str_radix(hex, 16).ok(),
            None => value.parse().ok(),
        }
    };
    let seconds = number("lease_time")?;
    if value("op")? != "BOOTREPLY"
        || value("dhcp_message_type")?
            .split_ascii_whitespace()
            .next()?
            != "ACK"
        || value("server_identifier")?.parse::<Ipv4Addr>().ok()? != AP
        || value("subnet_mask")?.parse::<Ipv4Addr>().ok()? != SUBNET_MASK
        || !client_address(addr)
        || addr != interface_ip
        || seconds == 0
    {
        return None;
    }
    Some(Lease {
        addr,
        xid: number("xid")?,
        seconds,
    })
}

#[cfg(any(target_os = "macos", test))]
fn matching_reply(
    source: SocketAddr,
    destination: SocketAddrV4,
    packet: &[u8],
    nonce: &[u8; NONCE_LEN],
) -> bool {
    source == destination.into() && packet == nonce
}

#[cfg(target_os = "macos")]
fn echo(socket: &UdpSocket, destination: SocketAddrV4, nonce: &[u8; NONCE_LEN]) -> io::Result<()> {
    if socket.send_to(nonce, destination)? != NONCE_LEN {
        return Err(io::Error::other("Short UDP send"));
    }
    let deadline = Instant::now() + Duration::from_secs(4);
    let mut packet = [0; NONCE_LEN + 1];
    loop {
        let timeout = deadline.saturating_duration_since(Instant::now());
        if timeout.is_zero() {
            return Err(io::Error::new(
                io::ErrorKind::TimedOut,
                "No matching UDP reply",
            ));
        }
        socket.set_read_timeout(Some(timeout))?;
        match socket.recv_from(&mut packet) {
            Ok((count, source)) if matching_reply(source, destination, &packet[..count], nonce) => {
                return Ok(());
            }
            Ok(_) => {}
            Err(err) if err.kind() == io::ErrorKind::Interrupted => continue,
            Err(err)
                if matches!(
                    err.kind(),
                    io::ErrorKind::WouldBlock | io::ErrorKind::TimedOut
                ) =>
            {
                return Err(io::Error::new(
                    io::ErrorKind::TimedOut,
                    "No matching UDP reply",
                ));
            }
            Err(err) => return Err(err),
        }
    }
}

#[cfg(target_os = "macos")]
pub fn client(interface: &str) -> Result<(), String> {
    use std::ffi::CString;
    use std::io::Read;
    use std::os::fd::AsRawFd;
    use std::process::Command;

    // SAFETY: if_nametoindex reads a valid NUL-terminated interface name.
    let name = CString::new(interface).map_err(|_| "Invalid interface name")?;
    let index = unsafe { libc::if_nametoindex(name.as_ptr()) };
    if index == 0 {
        return Err("Unknown Wi-Fi interface".into());
    }
    let ipconfig = |command| {
        let result = Command::new("/usr/sbin/ipconfig")
            .args([command, interface])
            .output()
            .ok()?;
        result
            .status
            .success()
            .then(|| String::from_utf8(result.stdout).ok())?
    };
    let deadline = Instant::now() + Duration::from_secs(25);
    let lease = loop {
        if let Some(lease) = ipconfig("getifaddr")
            .and_then(|ip| ip.trim().parse().ok())
            .and_then(|ip| lease(&ipconfig("getpacket")?, ip))
        {
            break lease;
        }
        if Instant::now() >= deadline {
            return Err(format!(
                "No DHCPv4 ACK from {AP} matches the active /24 address on {interface}"
            ));
        }
        std::thread::sleep(Duration::from_millis(500));
    };
    println!(
        "WIFI AP_DHCP_ACK interface={interface} addr={} mask={SUBNET_MASK} server={AP} xid={} lease_seconds={}",
        lease.addr, lease.xid, lease.seconds
    );
    let socket = UdpSocket::bind((lease.addr, 0)).map_err(|error| error.to_string())?;
    // SAFETY: the socket is open and IP_BOUND_IF expects an unsigned interface index.
    let result = unsafe {
        libc::setsockopt(
            socket.as_raw_fd(),
            libc::IPPROTO_IP,
            libc::IP_BOUND_IF,
            std::ptr::from_ref(&index).cast(),
            std::mem::size_of_val(&index) as libc::socklen_t,
        )
    };
    if result != 0 {
        return Err(format!(
            "Cannot bind UDP to {interface}: {}",
            io::Error::last_os_error()
        ));
    }
    let destination = SocketAddrV4::new(AP, PORT);
    let mut nonce = [0; NONCE_LEN];
    std::fs::File::open("/dev/urandom")
        .and_then(|mut random| random.read_exact(&mut nonce))
        .map_err(|error| format!("Cannot generate UDP nonce: {error}"))?;
    echo(&socket, destination, &nonce).map_err(|error| error.to_string())?;
    let local = socket.local_addr().map_err(|error| error.to_string())?;
    println!(
        "WIFI AP_UDP_REPLY local={local} peer={destination} bytes={NONCE_LEN} nonce={}",
        cli::hex(&nonce)
    );
    Ok(())
}

#[cfg(not(target_os = "macos"))]
pub fn client(_interface: &str) -> Result<(), String> {
    Err("wifi-ap-client uses macOS DHCP diagnostics".into())
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::{Cursor, Read};

    #[derive(Default)]
    struct Uart<'a> {
        read: Cursor<&'a [u8]>,
        written: Vec<u8>,
    }

    impl Read for Uart<'_> {
        fn read(&mut self, buffer: &mut [u8]) -> io::Result<usize> {
            self.read.read(buffer)
        }
    }

    impl Write for Uart<'_> {
        fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
            self.written.write(bytes)
        }

        fn flush(&mut self) -> io::Result<()> {
            Ok(())
        }
    }

    const C2_BOARD: &str = "WIFI AP_ROM chip=esp32c2 revision=eco4\n\
        WIFI AP_PASSWORD_SENT\n\
        WIFI AP_BSSID bssid=02:90:41:22:00:12\n\
        WIFI AP_READY ssid=GAgents-C2-AP channel=6 addr=192.168.4.1 mask=255.255.255.0\n\
        WIFI AP_CLIENT_CONNECTED\n\
        WIFI AP_LEASE addr=192.168.4.2\n\
        WIFI AP_UDP_OK peer=192.168.4.2:52110 bytes=16 nonce=00112233445566778899aabbccddeeff\n";

    const C2_PHONE: &str = "WIFI AP_IPHONE_JOIN ssid=GAgents-C2-AP addr=192.168.4.2 mask=255.255.255.0 router=192.168.4.1 bssid=02:90:41:22:00:12\n\
        WIFI AP_IPHONE_UDP_REPLY local=192.168.4.2:52110 peer=192.168.4.1:45550 bytes=16 nonce=00112233445566778899aabbccddeeff\n";

    const TIMING_C2: &str = "ESP-ROM:esp32c2-eco4-20240515\r\n\
        WIFI AP_INPUT password\r\n\
        WIFI AP_BSSID bssid=02:90:41:22:00:12\r\n\
        WIFI AP_READY ssid=GAgents-C2-AP channel=6 addr=192.168.4.1 mask=255.255.255.0\r\n";
    const TIMING_RAM: &str = "WIFI AP_RAM free_bytes=70000 largest_block=60000 \
        heap_managed_bytes=131072 rtc_free_bytes=0 rtc_managed_bytes=1024 probe_heap_bytes=0\r\n";

    #[test]
    fn times_ready_and_ram_without_recording_password_or_mac() {
        let input = format!("{TIMING_C2}test-password\r\n{TIMING_RAM}");
        let mut uart = Uart {
            read: Cursor::new(input.as_bytes()),
            ..Uart::default()
        };
        let password = b"test-password\n";
        let (sample, outcome) = timing_trial(
            &mut uart,
            &mut cli::Lines::default(),
            Instant::now(),
            Chip::Esp32c2,
            password,
            true,
        );
        assert_eq!(outcome, ("pass", ""));
        assert!(sample.password_sent_us.is_some() && sample.ap_ready_us.is_some());
        assert_eq!(sample.ram.unwrap().1, [70000, 60000, 131072, 0, 1024, 0]);
        assert_eq!(uart.written, password);

        let mut csv = Vec::new();
        sample.write(&mut csv, 1, outcome).unwrap();
        let csv = String::from_utf8(csv).unwrap();
        assert_eq!(csv.trim_end().split(',').count(), 13);
        assert!(csv.ends_with(",70000,60000,131072,0,1024,0\n"));
        assert!(!csv.contains("test-password") && !csv.contains("02:90:41:22:00:12"));
    }

    #[test]
    fn marks_ram_with_a_client_or_a_probe_as_incomplete() {
        let joined = "WIFI AP_CLIENT_CONNECTED aid=1\r\n";
        let probe = TIMING_RAM.replace("probe_heap_bytes=0", "probe_heap_bytes=1");
        for (remaining, failure) in [
            (format!("{joined}{TIMING_RAM}"), "client_connected"),
            (probe, "ram"),
        ] {
            let input = format!("{TIMING_C2}{remaining}");
            let mut uart = Uart {
                read: Cursor::new(input.as_bytes()),
                ..Uart::default()
            };
            let (sample, outcome) = timing_trial(
                &mut uart,
                &mut cli::Lines::default(),
                Instant::now(),
                Chip::Esp32c2,
                b"test-password\n",
                true,
            );
            assert!(sample.ap_ready_us.is_some());
            assert!(sample.ram.is_none());
            assert_eq!(outcome, ("incomplete_trace", failure));
        }
    }

    #[test]
    fn requires_an_ack_matching_the_active_interface_and_softap_subnet() {
        let addr = Ipv4Addr::new(192, 168, 4, 2);
        let packet = "op = BOOTREPLY\nxid = 0xfab32100\nyiaddr = 192.168.4.2\n\
            dhcp_message_type (uint8): ACK 0x5\nserver_identifier (ip): 192.168.4.1\n\
            lease_time (uint32): 0x1c20\nsubnet_mask (ip): 255.255.255.0\n";
        assert_eq!(
            lease(packet, addr),
            Some(Lease {
                addr,
                xid: 0xfab32100,
                seconds: 7200
            })
        );
        assert_eq!(lease(packet, AP), None);
        assert_eq!(lease(&packet.replace("ACK", "OFFER"), addr), None);
        assert_eq!(
            lease(&packet.replace("192.168.4.1", "192.168.4.9"), addr),
            None
        );
        assert_eq!(
            lease(&packet.replace("255.255.255.0", "255.255.0.0"), addr),
            None
        );
    }

    #[test]
    fn records_only_redacted_stages_and_requires_the_leased_udp_peer() {
        let password = b"sample-secret\n";
        let mut uart = Uart {
            read: Cursor::new(b"ESP-ROM:esp32c3-api1-20210207\r\nWIFI AP_INPUT password\r\n\
                accidentally echoed sample-secret\n\
                WIFI AP_READY ssid=GAgents-C3-AP channel=6 addr=192.168.4.1 mask=255.255.255.0\n\
                WIFI AP_CLIENT_CONNECTED mac=02:00:00:00:00:01 aid=1\n\
                WIFI AP_LEASE addr=192.168.4.2\n\
                WIFI AP_UDP_OK peer=192.168.4.3:9999 bytes=16 nonce=00000000000000000000000000000000\n\
                WIFI AP_UDP_OK peer=192.168.4.2:9999 bytes=16 nonce=00112233445566778899aabbccddeeff\n"),
            written: Vec::new(),
        };
        let mut evidence = Vec::new();
        capture_trace(
            &mut uart,
            &mut evidence,
            password,
            Chip::Esp32c3,
            Instant::now() + Duration::from_secs(1),
        )
        .unwrap();
        assert_eq!(uart.written, password);
        let evidence = String::from_utf8(evidence).unwrap();
        assert!(!evidence.contains("sample-secret"));
        assert!(!evidence.contains("02:00:00:00:00:01"));
        assert!(!evidence.contains("192.168.4.3"));
        assert!(evidence.ends_with("nonce=00112233445566778899aabbccddeeff\n"));
    }

    #[test]
    fn captures_c2_bssid_without_the_client_mac() {
        let boot = C2_BOARD
            .replace(
                "WIFI AP_ROM chip=esp32c2 revision=eco4",
                "ESP-ROM:esp32c2-eco4-20240515",
            )
            .replace("WIFI AP_PASSWORD_SENT", "WIFI AP_INPUT password")
            .replace(
                "WIFI AP_CLIENT_CONNECTED",
                "WIFI AP_CLIENT_CONNECTED mac=02:00:00:00:00:01",
            );
        let mut uart = Uart {
            read: Cursor::new(boot.as_bytes()),
            ..Uart::default()
        };
        let password = b"fixture pass phrase\n";
        let mut evidence = Vec::new();
        capture_trace(
            &mut uart,
            &mut evidence,
            password,
            Chip::Esp32c2,
            Instant::now() + Duration::from_secs(1),
        )
        .unwrap();
        assert_eq!(uart.written, password);
        assert_eq!(evidence, C2_BOARD.as_bytes());

        for banner in ["esp32c2-eco3-20240515", "esp32c3-api1-20210207"] {
            let boot = format!("ESP-ROM:{banner}\r\nWIFI AP_INPUT password\r\n");
            let mut uart = Uart {
                read: Cursor::new(boot.as_bytes()),
                ..Uart::default()
            };
            let mut evidence = Vec::new();
            assert!(capture_trace(
                &mut uart,
                &mut evidence,
                password,
                Chip::Esp32c2,
                Instant::now() + Duration::from_secs(1)
            )
            .is_err());
            assert!(uart.written.is_empty());
            assert!(evidence.is_empty());
        }
    }

    #[test]
    fn verifies_same_boot_lease_bssid_and_phone_nonce() {
        let chip = Chip::Esp32c2;
        assert!(verify_round(C2_BOARD, C2_PHONE, chip).is_ok());
        for (old, new) in [
            ("GAgents-C2-AP", "GAgents-C3-AP"),
            ("addr=192.168.4.2", "addr=192.168.4.3"),
            ("mask=255.255.255.0", "mask=255.255.0.0"),
            ("bssid=02:90:41:22:00:12", "bssid=02:90:41:22:00:13"),
            ("bytes=16", "bytes=15"),
            ("52110", "52111"),
            ("45550", "45551"),
            ("eeff", "ee00"),
        ] {
            assert!(
                verify_round(C2_BOARD, &C2_PHONE.replace(old, new), chip).is_err(),
                "{old}"
            );
        }
        for board in [
            C2_BOARD.replace("WIFI AP_BSSID bssid=02:90:41:22:00:12\n", ""),
            C2_BOARD.replace(
                "WIFI AP_UDP_OK",
                "WIFI AP_CLIENT_DISCONNECTED\nWIFI AP_CLIENT_CONNECTED\nWIFI AP_UDP_OK",
            ),
            format!("{C2_BOARD}{C2_BOARD}"),
        ] {
            assert!(verify_round(&board, C2_PHONE, chip).is_err());
        }
    }

    #[test]
    fn requires_the_exact_source_address_port_and_udp_payload() {
        let destination = SocketAddrV4::new(AP, 45550);
        let nonce = [0x4d; NONCE_LEN];
        assert!(matching_reply(
            destination.into(),
            destination,
            &nonce,
            &nonce
        ));
        let wrong_port = SocketAddrV4::new(AP, 45551);
        let wrong_ip = SocketAddrV4::new(Ipv4Addr::new(192, 168, 4, 3), 45550);
        for source in [wrong_port, wrong_ip] {
            assert!(!matching_reply(source.into(), destination, &nonce, &nonce));
        }
        let mut extra = [0x4d; NONCE_LEN + 1];
        assert!(!matching_reply(
            destination.into(),
            destination,
            &extra,
            &nonce
        ));
        extra[0] ^= 1;
        assert!(!matching_reply(
            destination.into(),
            destination,
            &extra[..NONCE_LEN],
            &nonce
        ));
    }
}
