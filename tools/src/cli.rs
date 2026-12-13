use crate::{serial, TargetOptions};
use serialport::{SerialPort, TTYPort};
use std::collections::VecDeque;
use std::io::{self, ErrorKind, Read, Write};
use std::os::unix::net::UnixStream;
use std::sync::mpsc;
use std::thread;
use std::time::{Duration, Instant};

const READ_TIMEOUT: Duration = Duration::from_millis(25);
const READY_TIMEOUT: Duration = Duration::from_secs(5);
const REPLY_TIMEOUT: Duration = Duration::from_secs(1);
const STARTUP_SAMPLES: usize = 20;
const ECHO_SAMPLES: usize = 200;
const ECHO_REQUEST: &[u8] = b"echo 0123456789ABCDEF0123456789ABCDEF\n";
const ECHO_REPLY: &[u8] = b"OK 0123456789ABCDEF0123456789ABCDEF";
const MAX_WIRE_LINE: usize = 256;

pub(crate) fn retryable(error: &io::Error) -> bool {
    matches!(
        error.kind(),
        ErrorKind::TimedOut | ErrorKind::Interrupted | ErrorKind::WouldBlock
    )
}

pub fn console(tty: &mut TTYPort, port: &str, baud: u32) -> Result<(), String> {
    tty.set_timeout(READ_TIMEOUT)
        .map_err(|err| err.to_string())?;
    let (input, pending) = mpsc::sync_channel(4);
    thread::spawn(move || {
        let mut stdin = io::stdin().lock();
        let mut buffer = [0; 1024];
        loop {
            let data = match stdin.read(&mut buffer) {
                Ok(0) => break,
                Ok(size) => Ok(buffer[..size].to_vec()),
                Err(error) if error.kind() == ErrorKind::Interrupted => continue,
                Err(error) => {
                    let _ = input.send(Err(error));
                    break;
                }
            };
            if input.send(data).is_err() {
                break;
            }
        }
    });

    eprintln!("Console on {port} at {baud} 8N1. Enter a command, Ctrl-C to exit.");
    let mut stdout = io::stdout().lock();
    let mut buffer = [0; 1024];
    let mut eof = None;
    loop {
        loop {
            match pending.try_recv() {
                Ok(Ok(bytes)) => tty
                    .write_all(&bytes)
                    .map_err(|err| format!("Cannot write {port}: {err}"))?,
                Ok(Err(err)) => return Err(format!("Cannot read console input: {err}")),
                Err(mpsc::TryRecvError::Empty) => break,
                Err(mpsc::TryRecvError::Disconnected) => {
                    eof.get_or_insert_with(|| Instant::now() + REPLY_TIMEOUT);
                    break;
                }
            }
        }
        match tty.read(&mut buffer) {
            Ok(0) => return Err(format!("Serial port disconnected: {port}")),
            Ok(size) => stdout
                .write_all(&buffer[..size])
                .and_then(|()| stdout.flush())
                .map_err(|err| format!("Cannot print serial output: {err}"))?,
            Err(err) if retryable(&err) => {}
            Err(err) => return Err(format!("Cannot read {port}: {err}")),
        }
        if eof.is_some_and(|deadline| Instant::now() >= deadline) {
            return Ok(());
        }
    }
}

pub(crate) struct Line {
    pub bytes: Vec<u8>,
    pub first: Instant,
    pub end: Instant,
}

impl Line {
    pub(crate) fn body(&self) -> Option<&[u8]> {
        self.bytes.strip_suffix(b"\r")
    }
}

#[derive(Default)]
pub(crate) struct Lines {
    pending: VecDeque<Line>,
    partial: Vec<u8>,
    first: Option<Instant>,
    ignore_beats: bool,
}

impl Lines {
    pub(crate) fn ingest(&mut self, bytes: &[u8], received: Instant) {
        for &byte in bytes {
            let first = *self.first.get_or_insert(received);
            if byte == b'\n' {
                self.pending.push_back(Line {
                    bytes: std::mem::take(&mut self.partial),
                    first,
                    end: received,
                });
                self.first = None;
            } else if self.partial.len() < MAX_WIRE_LINE {
                self.partial.push(byte);
            }
        }
    }

    pub(crate) fn pop(&mut self) -> Option<Line> {
        self.pending.pop_front()
    }

    pub(crate) fn next(
        &mut self,
        io: &mut impl Read,
        deadline: Instant,
    ) -> io::Result<Option<Line>> {
        let mut buffer = [0; 256];
        loop {
            if let Some(line) = self.pop() {
                if self.ignore_beats && line.body().and_then(crate::stress::parse_beat).is_some() {
                    continue;
                }
                return Ok((line.end <= deadline).then_some(line));
            }
            if Instant::now() >= deadline {
                return Ok(None);
            }
            match io.read(&mut buffer) {
                Ok(0) => {
                    return Err(io::Error::new(
                        ErrorKind::UnexpectedEof,
                        "UART disconnected",
                    ))
                }
                Ok(size) => self.ingest(&buffer[..size], Instant::now()),
                Err(err) if retryable(&err) => {}
                Err(err) => return Err(err),
            }
        }
    }

    fn ready(&mut self, io: &mut impl Read, start: Instant) -> io::Result<Option<Line>> {
        while let Some(line) = self.next(io, start + READY_TIMEOUT)? {
            if line.body() == Some(b"ready") {
                return Ok(Some(line));
            }
        }
        Ok(None)
    }
}

fn milliseconds(elapsed: Duration) -> f64 {
    elapsed.as_secs_f64() * 1000.0
}

fn stats(name: &str, samples: &mut [f64]) {
    if samples.is_empty() {
        return;
    }
    samples.sort_unstable_by(f64::total_cmp);
    let n = samples.len();
    let median = (samples[(n - 1) / 2] + samples[n / 2]) / 2.0;
    let p95 = samples[(n * 95).div_ceil(100) - 1];
    eprintln!("{name}: n={n}, median={median:.3} ms, p95={p95:.3} ms");
}

pub(crate) fn hex(bytes: &[u8]) -> String {
    bytes.iter().map(|byte| format!("{byte:02x}")).collect()
}

fn sample(
    phase: &str,
    trial: usize,
    request: &[u8],
    start: Instant,
    line: Option<&Line>,
    valid: bool,
) {
    let request = hex(request);
    if let Some(line) = line {
        let status = if valid { "ok" } else { "wrong" };
        let first = milliseconds(line.first.saturating_duration_since(start));
        let end = milliseconds(line.end.saturating_duration_since(start));
        println!(
            "{phase},{trial},{status},{first:.6},{end:.6},{request},{}0a",
            hex(&line.bytes)
        );
    } else {
        println!("{phase},{trial},timeout,,,{request},");
    }
}

fn exchange(
    io: &mut (impl Read + Write),
    lines: &mut Lines,
    request: &[u8],
) -> Result<(Instant, Option<Line>), String> {
    let start = Instant::now();
    io.write_all(request)
        .map_err(|err| format!("Writing CLI request: {err}"))?;
    let line = lines
        .next(io, start + REPLY_TIMEOUT)
        .map_err(|err| err.to_string())?;
    Ok((start, line))
}

fn check(
    io: &mut (impl Read + Write),
    lines: &mut Lines,
    name: &str,
    request: &[u8],
    test: impl FnOnce(&[u8]) -> bool,
) -> Result<(), String> {
    let (start, line) = exchange(io, lines, request)?;
    let valid = line
        .as_ref()
        .is_some_and(|line| line.first >= start && line.body().is_some_and(test));
    sample(name, 1, request, start, line.as_ref(), valid);
    if valid {
        Ok(())
    } else if let Some(line) = line {
        Err(format!(
            "{name}: unexpected UART reply {:?}",
            String::from_utf8_lossy(&line.bytes)
        ))
    } else {
        Err(format!("{name}: reply timed out"))
    }
}

fn uptime_ms(line: &[u8]) -> Option<u64> {
    std::str::from_utf8(line.strip_prefix(b"OK uptime_ms=")?)
        .ok()?
        .parse()
        .ok()
}

fn verify(
    io: &mut (impl Read + Write),
    lines: &mut Lines,
    board: &str,
    target: &TargetOptions<'_>,
    ready: Instant,
) -> Result<(), String> {
    let mut first_uptime = None;
    let host_elapsed = ready.elapsed().as_millis() as u64;
    check(io, lines, "uptime_initial", b"uptime\n", |line| {
        first_uptime = uptime_ms(line);
        first_uptime.is_some_and(|ms| ms <= host_elapsed + 100)
    })?;
    let info = format!(
        "OK board={board} soc={} baud={}",
        target.chip.name(),
        target.console_baud
    );
    let limit = format!("echo {}\r\n", "x".repeat(59));
    let limit_reply = format!("OK {}", "x".repeat(59));
    let too_long = format!("echo {}\r\n", "x".repeat(60));
    for (name, request, expected) in [
        (
            "help_lf",
            &b"help\n"[..],
            &b"OK help | echo <text> | info | uptime"[..],
        ),
        ("echo_cr", b"echo  keep\t spaces \r", b"OK  keep\t spaces "),
        ("info_crlf", b"info\r\n", info.as_bytes()),
        ("unknown", b"unknown\n", b"ERR unknown-command"),
        ("echo_missing", b"echo \n", b"ERR arguments"),
        ("help_arguments", b"help extra\n", b"ERR arguments"),
        ("info_arguments", b"info extra\n", b"ERR arguments"),
        ("uptime_arguments", b"uptime extra\n", b"ERR arguments"),
        ("invalid_byte", b"echo \xff\n", b"ERR invalid-ascii"),
        ("line_64", limit.as_bytes(), limit_reply.as_bytes()),
        ("line_65", too_long.as_bytes(), b"ERR line-too-long"),
        ("recover", b"echo recovered\n", b"OK recovered"),
    ] {
        check(io, lines, name, request, |body| body == expected)?;
    }
    thread::sleep(Duration::from_millis(20));
    check(io, lines, "uptime_later", b"uptime\r\n", |line| {
        uptime_ms(line)
            .zip(first_uptime)
            .is_some_and(|(later, first)| later > first)
    })
}

fn echo_bench<T: Read + Write>(
    io: &mut T,
    lines: &mut Lines,
    mut recover: impl FnMut(&mut T) -> Result<Lines, String>,
) -> Result<(), String> {
    let mut first = Vec::new();
    let mut end = Vec::new();
    let mut wrong = 0;
    let mut timeout = 0;
    for trial in 1..=ECHO_SAMPLES {
        let (start, line) = exchange(io, lines, ECHO_REQUEST)?;
        let valid = line
            .as_ref()
            .is_some_and(|line| line.first >= start && line.body() == Some(ECHO_REPLY));
        sample("echo", trial, ECHO_REQUEST, start, line.as_ref(), valid);
        match line {
            Some(line) if valid => {
                first.push(milliseconds(line.first - start));
                end.push(milliseconds(line.end - start));
                continue;
            }
            Some(_) => wrong += 1,
            None => timeout += 1,
        }
        // Drop any late reply before issuing another identical request.
        if trial < ECHO_SAMPLES {
            *lines = recover(io)?;
        }
    }
    stats("echo_first", &mut first);
    stats("echo_line", &mut end);
    eprintln!("echo: wrong={wrong}, timeout={timeout}");
    if wrong + timeout == 0 {
        Ok(())
    } else {
        Err(format!("Echo replies: {wrong} wrong, {timeout} timed out"))
    }
}

fn start_report(endpoint: &str, board: &str, target: &TargetOptions<'_>) {
    eprintln!(
        "CLI check on {endpoint}, {board}, {} {} 8N1",
        target.chip.name(),
        target.console_baud
    );
    println!("phase,trial,status,first_ms,line_ms,request_hex,response_hex");
}

pub fn check_serial(port: &str, board: &str, target: &TargetOptions<'_>) -> Result<(), String> {
    let mut tty = serial::open(port, target.console_baud)?;
    tty.set_timeout(READ_TIMEOUT)
        .map_err(|err| err.to_string())?;
    start_report(port, board, target);
    let mut startup = Vec::new();
    let mut final_ready = None;
    let mut lines = Lines::default();
    for trial in 1..=STARTUP_SAMPLES {
        lines = Lines::default();
        let start = serial::reset_for_timing(&mut tty)?;
        let ready = lines
            .ready(&mut tty, start)
            .map_err(|err| err.to_string())?;
        sample(
            "startup",
            trial,
            b"",
            start,
            ready.as_ref(),
            ready.is_some(),
        );
        final_ready = ready.map(|line| {
            startup.push(milliseconds(line.first - start));
            line.end
        });
    }
    stats("startup", &mut startup);
    let missing = STARTUP_SAMPLES - startup.len();
    eprintln!("startup: timeout={missing}");
    let ready = final_ready.ok_or("Final reset did not reach ready")?;
    verify(&mut tty, &mut lines, board, target, ready)?;
    echo_bench(&mut tty, &mut lines, |tty| {
        let start = serial::reset_for_timing(tty)?;
        let mut lines = Lines::default();
        lines
            .ready(tty, start)
            .map_err(|err| err.to_string())?
            .ok_or("Recovery reset did not reach ready")?;
        Ok(lines)
    })?;
    if missing == 0 {
        Ok(())
    } else {
        Err(format!("{missing} startup sample(s) timed out"))
    }
}

pub fn check_socket(
    path: &str,
    board: &str,
    target: &TargetOptions<'_>,
    concurrent: bool,
) -> Result<(), String> {
    let mut socket =
        UnixStream::connect(path).map_err(|err| format!("Cannot connect to {path}: {err}"))?;
    socket
        .set_read_timeout(Some(READ_TIMEOUT))
        .map_err(|err| err.to_string())?;
    let mut lines = Lines {
        ignore_beats: concurrent,
        ..Lines::default()
    };
    let start = Instant::now();
    start_report(path, board, target);
    let ready = lines
        .ready(&mut socket, start)
        .map_err(|err| err.to_string())?
        .ok_or("Simulated UART did not reach ready")?;
    verify(&mut socket, &mut lines, board, target, ready.end)?;
    echo_bench(&mut socket, &mut lines, |_| {
        Err("UART simulation failed an echo trial".into())
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn timestamps_the_first_byte_and_line_end_across_reads() {
        let mut lines = Lines::default();
        let sent = Instant::now();
        let first = sent + Duration::from_millis(3);
        let end = sent + Duration::from_millis(5);
        let deadline = sent + REPLY_TIMEOUT;
        lines.ingest(b"OK text", first);
        lines.ingest(b"\r\nERR arguments\n", end);

        let reply = lines.next(&mut io::empty(), deadline).unwrap().unwrap();
        assert_eq!(reply.body(), Some(&b"OK text"[..]));
        assert_eq!((reply.first, reply.end), (first, end));
        let malformed = lines.next(&mut io::empty(), deadline).unwrap().unwrap();
        assert_eq!(malformed.body(), None);
        assert_eq!((malformed.first, malformed.end), (end, end));
    }
}
