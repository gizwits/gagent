mod pacer;
mod report;

use crate::cli::{retryable, Line, Lines};
use crate::{serial, TargetOptions};
use serialport::SerialPort;
use std::io::{self, Read, Write};
use std::os::unix::net::UnixStream;
use std::sync::mpsc::{self, SyncSender};
use std::thread;
use std::time::{Duration, Instant};

const READY_TIMEOUT: Duration = Duration::from_secs(5);
const REPLY_TIMEOUT: Duration = Duration::from_secs(1);
const OBSERVATION: Duration = Duration::from_secs(2);
const FIRST_SEND: Duration = Duration::from_millis(2125);
const READ_TIMEOUT: Duration = Duration::from_millis(10);
const WRITE_TIMEOUT: Duration = Duration::from_millis(100);
const REQUEST_BYTES: usize = 38;
const RESPONSE_BYTES: usize = 37;
const BURST_COUNT: usize = 32;
const BURST_PHASE_MS: [u64; 5] = [0, 100, 350, 575, 820];
const RECOVERY_COUNT: usize = 3;

#[derive(Clone, Copy, PartialEq)]
enum Load {
    Idle,
    Rate(u32),
    Burst,
}

impl Load {
    fn schedule(self, baud: u32) -> (usize, Duration) {
        match self {
            Self::Idle => (0, Duration::from_secs(1)),
            Self::Burst => (BURST_COUNT, Duration::ZERO),
            Self::Rate(percent) => {
                let denominator = 10 * REQUEST_BYTES as u32 * 100;
                let rate = (baud * percent + denominator / 2) / denominator;
                (rate as usize, Duration::from_secs(1))
            }
        }
    }

    fn name(self) -> &'static str {
        match self {
            Self::Idle => "idle",
            Self::Rate(25) => "25",
            Self::Rate(60) => "60",
            Self::Rate(90) => "90",
            Self::Burst => "burst",
            Self::Rate(_) => unreachable!(),
        }
    }
}

struct Options<'a> {
    load: Load,
    seconds: u32,
    endpoint: &'a str,
    socket: bool,
}

impl<'a> Options<'a> {
    fn parse(mut args: &'a [&'a str]) -> Result<Self, String> {
        let mut load = None;
        let mut seconds = 60;
        while let [option, value, rest @ ..] = args {
            match *option {
                "--load" => {
                    load = Some(match *value {
                        "idle" => Load::Idle,
                        "25" => Load::Rate(25),
                        "60" => Load::Rate(60),
                        "90" => Load::Rate(90),
                        "burst" => Load::Burst,
                        _ => return Err("Expected --load idle, 25, 60, 90, or burst".into()),
                    });
                }
                "--seconds" => {
                    seconds = value.parse().map_err(|_| "Expected --seconds 1..600")?;
                    if !(1..=600).contains(&seconds) {
                        return Err("Expected --seconds 1..600".into());
                    }
                }
                _ => break,
            }
            args = rest;
        }
        let (endpoint, socket) = match args {
            [port] if !port.starts_with('-') => (*port, false),
            ["--socket", path] => (*path, true),
            _ => return Err("Specify one TTY port or --socket PATH".into()),
        };
        Ok(Self {
            load: load.ok_or("Expected --load idle, 25, 60, 90, or burst")?,
            seconds,
            endpoint,
            socket,
        })
    }
}

#[derive(Clone, Copy)]
struct Windows {
    ready: Instant,
    start: Instant,
    stop: Instant,
    recovery: Instant,
    end: Instant,
}

impl Windows {
    fn new(ready: Instant, seconds: u32) -> Self {
        let start = ready + FIRST_SEND;
        let stop = start + Duration::from_secs(seconds.into());
        let recovery = stop + OBSERVATION;
        Self {
            ready,
            start,
            stop,
            recovery,
            end: recovery + OBSERVATION,
        }
    }
}

#[derive(Clone, Copy, PartialEq)]
enum Phase {
    Load,
    Recovery,
}

struct Request {
    seq: u32,
    phase: Phase,
    planned: Instant,
    start: Option<Instant>,
    end: Option<Instant>,
    written: usize,
    write_error: Option<io::ErrorKind>,
}

impl Request {
    fn fully_written(&self) -> bool {
        self.written == REQUEST_BYTES
    }
}

fn payload(seq: u32) -> String {
    format!("{seq:08X}0123456789ABCDEF01234567")
}

fn request_bytes(seq: u32) -> String {
    format!("echo {}\n", payload(seq))
}

fn response_bytes(seq: u32) -> String {
    format!("OK {}\r", payload(seq))
}

fn sequence(bytes: &[u8]) -> Option<u32> {
    if bytes.len() != 8 || !bytes.iter().all(u8::is_ascii_hexdigit) {
        return None;
    }
    u32::from_str_radix(std::str::from_utf8(bytes).ok()?, 16).ok()
}

pub(crate) fn parse_beat(body: &[u8]) -> Option<(u8, u32)> {
    match body {
        [b't', b'i', b'c', b'k', b' ', lane @ (b'A' | b'B'), b' ', seq @ ..]
            if seq.iter().all(|byte| !byte.is_ascii_lowercase()) =>
        {
            Some((*lane, sequence(seq)?))
        }
        _ => None,
    }
}

fn send(
    writer: &mut impl Write,
    pacer: &mut pacer::Pacer,
    seq: u32,
    phase: Phase,
    planned: Instant,
    deadline: Instant,
) -> Request {
    let bytes = request_bytes(seq);
    let mut request = Request {
        seq,
        phase,
        planned,
        start: None,
        end: None,
        written: 0,
        write_error: None,
    };
    pacer.wait_until(planned);
    let start = Instant::now();
    if start >= deadline {
        return request;
    }
    request.start = Some(start);
    while !request.fully_written() {
        match writer.write(&bytes.as_bytes()[request.written..]) {
            Ok(0) => {
                request.write_error = Some(io::ErrorKind::WriteZero);
                break;
            }
            Ok(count) => request.written += count,
            Err(error) if error.kind() == io::ErrorKind::Interrupted => continue,
            Err(error) => {
                request.write_error = Some(error.kind());
                break;
            }
        }
        if !request.fully_written() && Instant::now() >= deadline {
            request.write_error = Some(io::ErrorKind::TimedOut);
            break;
        }
    }
    request.end = Some(Instant::now());
    request
}

fn send_schedule(
    writer: &mut impl Write,
    options: &Options<'_>,
    baud: u32,
    w: Windows,
) -> Vec<Request> {
    #[cfg(target_os = "macos")]
    let mut pacer = pacer::Pacer::new();
    let (per_second, span) = options.load.schedule(baud);
    let mut requests = Vec::with_capacity(per_second * options.seconds as usize + RECOVERY_COUNT);
    for second in 0..options.seconds {
        let phase_ms = if options.load == Load::Burst {
            BURST_PHASE_MS[second as usize % BURST_PHASE_MS.len()]
        } else {
            0
        };
        let base = w.start + Duration::from_secs(second.into()) + Duration::from_millis(phase_ms);
        for slot in 0..per_second {
            let offset =
                Duration::from_nanos(span.as_nanos() as u64 * slot as u64 / per_second as u64);
            requests.push(send(
                writer,
                &mut pacer,
                requests.len() as u32 + 1,
                Phase::Load,
                base + offset,
                w.stop,
            ));
        }
    }
    for slot in 0..RECOVERY_COUNT {
        let planned = w.recovery + Duration::from_millis(250 * slot as u64);
        requests.push(send(
            writer,
            &mut pacer,
            requests.len() as u32 + 1,
            Phase::Recovery,
            planned,
            w.end,
        ));
    }
    requests
}

#[derive(Default)]
struct Trace {
    lines: Vec<Line>,
    batches: Vec<(Instant, Vec<u8>)>,
    error: Option<String>,
    observed_until: Option<Instant>,
    windows: Option<Windows>,
}

fn receive(
    mut reader: impl Read,
    zero: Instant,
    seconds: u32,
    ready: SyncSender<Windows>,
) -> Trace {
    let mut trace = Trace::default();
    let mut lines = Lines::default();
    let mut end = zero + READY_TIMEOUT;
    let mut bytes = [0; 4096];
    loop {
        let now = Instant::now();
        if now >= end {
            trace.observed_until = Some(now);
            break;
        }
        match reader.read(&mut bytes) {
            Ok(0) => {
                trace.error = Some("UART disconnected".into());
                trace.observed_until = Some(Instant::now());
                break;
            }
            Ok(size) => {
                let stamp = Instant::now();
                trace.batches.push((stamp, bytes[..size].to_vec()));
                lines.ingest(&bytes[..size], stamp);
                while let Some(line) = lines.pop() {
                    if trace.windows.is_none() && line.end < end && line.body() == Some(b"ready") {
                        let windows = Windows::new(line.end, seconds);
                        trace.windows = Some(windows);
                        end = windows.end;
                        let _ = ready.send(windows);
                    }
                    trace.lines.push(line);
                }
            }
            Err(error) if retryable(&error) => {}
            Err(error) => {
                trace.error = Some(error.to_string());
                trace.observed_until = Some(Instant::now());
                break;
            }
        }
    }
    trace
}

fn measure(
    reader: impl Read + Send,
    mut writer: impl Write,
    zero: Instant,
    options: &Options<'_>,
    baud: u32,
) -> Result<(), String> {
    let (trace, requests) = thread::scope(|scope| {
        let (ready, notification) = mpsc::sync_channel(1);
        let capture = scope.spawn(move || receive(reader, zero, options.seconds, ready));
        let requests = notification
            .recv()
            .ok()
            .map(|windows| send_schedule(&mut writer, options, baud, windows))
            .unwrap_or_default();
        (
            capture.join().expect("UART capture thread panicked"),
            requests,
        )
    });
    let mut out = io::BufWriter::new(io::stdout().lock());
    let result = report::emit(&mut out, zero, options, baud, &trace, &requests)
        .map_err(|error| format!("Writing UART samples: {error}"))?;
    out.flush()
        .map_err(|error| format!("Writing UART samples: {error}"))?;
    result
}

pub fn run(args: &[&str], target: &TargetOptions<'_>) -> Result<(), String> {
    let options = Options::parse(args)?;
    let baud = target.console_baud;
    if baud > 1_000_000 {
        return Err("uart-stress supports baud rates up to 1000000".into());
    }
    if matches!(options.load, Load::Rate(_)) && options.load.schedule(baud).0 == 0 {
        return Err("Baud rate is too low for the selected load".into());
    }
    if options.socket {
        let socket = UnixStream::connect(options.endpoint)
            .map_err(|error| format!("Cannot connect to {}: {error}", options.endpoint))?;
        let zero = Instant::now();
        socket
            .set_read_timeout(Some(READ_TIMEOUT))
            .map_err(|error| error.to_string())?;
        socket
            .set_write_timeout(Some(WRITE_TIMEOUT))
            .map_err(|error| error.to_string())?;
        let reader = socket.try_clone().map_err(|error| error.to_string())?;
        measure(reader, socket, zero, &options, baud)
    } else {
        // serial::open opens exclusively. Both handles refer to the same open TTY.
        let mut writer = serial::open(options.endpoint, baud)?;
        let mut reader = writer
            .try_clone_native()
            .map_err(|error| error.to_string())?;
        writer
            .set_timeout(WRITE_TIMEOUT)
            .map_err(|error| error.to_string())?;
        reader
            .set_timeout(READ_TIMEOUT)
            .map_err(|error| error.to_string())?;
        let zero = serial::reset_for_timing(&mut writer)?;
        measure(reader, writer, zero, &options, baud)
    }
}
