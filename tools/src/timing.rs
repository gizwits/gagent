//! Measure UART arrival times on the host, leaving the flashed image intact.

use crate::serial;
use std::collections::VecDeque;
use std::io::{ErrorKind, Read};
use std::time::{Duration, Instant};

const LINE_TIMEOUT: Duration = Duration::from_secs(5);

pub struct Options<'a> {
    pub port: Option<&'a str>,
    startup_samples: usize,
    intervals: usize,
    periodic: bool,
}

impl<'a> Options<'a> {
    pub fn parse(args: &[&'a str]) -> Result<Self, String> {
        let mut options = Self {
            port: None,
            startup_samples: 20,
            intervals: 30,
            periodic: false,
        };
        let mut args = args.iter().copied();
        while let Some(arg) = args.next() {
            match arg {
                "--periodic" => options.periodic = true,
                "--startup" | "--intervals" => {
                    let count = args
                        .next()
                        .and_then(|value| value.parse::<usize>().ok())
                        .filter(|&value| value > 0)
                        .ok_or_else(|| format!("{arg} needs a positive integer"))?;
                    if arg == "--startup" {
                        options.startup_samples = count;
                    } else {
                        options.intervals = count;
                    }
                }
                port if !port.starts_with('-') && options.port.is_none() => {
                    options.port = Some(port);
                }
                _ => return Err(format!("Unexpected timing argument: {arg}")),
            }
        }
        Ok(options)
    }
}

pub fn measure(port: &str, baud: u32, options: &Options<'_>) -> Result<(), String> {
    let mut tty = serial::open(port, baud)?;
    let (ready, mut streams, interval_scope) = if options.periodic {
        (
            Message::Ready,
            vec![
                PeriodStream::new(Message::TickA, "A_", 250.0),
                PeriodStream::new(Message::TickB, "B_", 1000.0),
            ],
            " per stream",
        )
    } else {
        (
            Message::Hello,
            vec![PeriodStream::new(Message::Hello, "", 1000.0)],
            "",
        )
    };
    println!(
        "Timing {port} at {baud} 8N1 ({} resets, {} steady-state intervals{interval_scope})",
        options.startup_samples, options.intervals
    );

    let mut startup = Vec::new();
    let mut reader = LineReader::default();
    for trial in 1..=options.startup_samples {
        reader = LineReader::default();
        let reset_requested = serial::reset_for_timing(&mut tty)?;
        let first = reader
            .next(&mut tty, Instant::now() + LINE_TIMEOUT, ready, |message| {
                message == ready
            })
            .map_err(|error| format!("Startup sample {trial}: {error}"))?;
        startup.push((first.at - reset_requested).as_secs_f64() * 1000.0);
    }
    summarize("startup_ms", &startup);
    print_samples("startup_samples_ms", &startup);

    collect_periods(&mut reader, &mut tty, &mut streams, options.intervals)?;
    for stream in streams {
        let prefix = stream.prefix;
        summarize(&format!("{prefix}period_ms"), &stream.samples);
        summarize(
            &format!("{prefix}absolute_period_error_ms"),
            &stream.absolute_errors(),
        );
        print_samples(&format!("{prefix}period_samples_ms"), &stream.samples);
    }
    Ok(())
}

struct PeriodStream {
    message: Message,
    prefix: &'static str,
    nominal_ms: f64,
    previous: Option<Instant>,
    discard_first_interval: bool,
    samples: Vec<f64>,
}

impl PeriodStream {
    fn new(message: Message, prefix: &'static str, nominal_ms: f64) -> Self {
        Self {
            message,
            prefix,
            nominal_ms,
            previous: None,
            // The startup measurement already consumed the first Hello line.
            discard_first_interval: message != Message::Hello,
            samples: Vec::new(),
        }
    }

    fn record(&mut self, at: Instant) {
        let Some(previous) = self.previous.replace(at) else {
            return;
        };
        if !std::mem::take(&mut self.discard_first_interval) {
            self.samples.push((at - previous).as_secs_f64() * 1000.0);
        }
    }

    fn absolute_errors(&self) -> Vec<f64> {
        self.samples
            .iter()
            .map(|period| (period - self.nominal_ms).abs())
            .collect()
    }
}

fn collect_periods(
    reader: &mut LineReader,
    tty: &mut impl Read,
    streams: &mut [PeriodStream],
    count: usize,
) -> Result<(), String> {
    let started = Instant::now();
    // Give each stream its own deadline so A cannot keep a missing B alive.
    while let Some(waiting) = streams
        .iter()
        .filter(|stream| stream.samples.len() < count)
        .min_by_key(|stream| stream.previous.unwrap_or(started))
    {
        let deadline = waiting.previous.unwrap_or(started) + LINE_TIMEOUT;
        let next = reader
            .next(tty, deadline, waiting.message, |message| {
                streams
                    .iter()
                    .any(|stream| stream.message == message && stream.samples.len() < count)
            })
            .map_err(|error| match (waiting.message, waiting.previous) {
                (Message::Hello, Some(_)) => {
                    format!("Period sample {}: {error}", waiting.samples.len() + 1)
                }
                _ => error,
            })?;
        let stream = streams
            .iter_mut()
            .find(|stream| stream.message == next.message)
            .expect("the reader returns only a configured stream");
        stream.record(next.at);
    }
    Ok(())
}

fn summarize(label: &str, samples: &[f64]) {
    let mut ordered = samples.to_vec();
    ordered.sort_unstable_by(f64::total_cmp);
    let n = ordered.len();
    let median = (ordered[(n - 1) / 2] + ordered[n / 2]) / 2.0;
    let p95 = ordered[n - n / 20 - 1]; // Nearest-rank 95th percentile.
    let min = ordered[0];
    let max = ordered[n - 1];
    println!(
        "{label} count={n} min={min:.3} median={median:.3} p95={p95:.3} max={max:.3} peak_to_peak={:.3}",
        max - min
    );
}

fn print_samples(label: &str, samples: &[f64]) {
    let samples = samples
        .iter()
        .map(|sample| format!("{sample:.3}"))
        .collect::<Vec<_>>();
    println!("{label}={}", samples.join(","));
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Message {
    Hello,
    Ready,
    TickA,
    TickB,
}

impl Message {
    const ALL: [Self; 4] = [Self::Hello, Self::Ready, Self::TickA, Self::TickB];

    const fn text(self) -> &'static str {
        match self {
            Self::Hello => "hello world",
            Self::Ready => "ready",
            Self::TickA => "tick A",
            Self::TickB => "tick B",
        }
    }
}

#[derive(Debug, PartialEq, Eq)]
struct Arrival {
    message: Message,
    at: Instant,
}

#[derive(Default)]
struct LineReader {
    line: Line,
    arrivals: VecDeque<Arrival>,
}

impl LineReader {
    fn next(
        &mut self,
        tty: &mut impl Read,
        deadline: Instant,
        waiting: Message,
        accept: impl Fn(Message) -> bool,
    ) -> Result<Arrival, String> {
        let mut buffer = [0; 512];
        loop {
            if let Some(arrival) = self.arrivals.pop_front() {
                if arrival.at > deadline {
                    break;
                }
                if accept(arrival.message) {
                    return Ok(arrival);
                }
                continue;
            }
            if Instant::now() >= deadline {
                break;
            }
            match tty.read(&mut buffer) {
                Ok(0) => return Err("Serial port disconnected".into()),
                Ok(size) => self.ingest(&buffer[..size], Instant::now()),
                Err(error)
                    if matches!(
                        error.kind(),
                        ErrorKind::TimedOut | ErrorKind::Interrupted | ErrorKind::WouldBlock
                    ) => {}
                Err(error) => return Err(format!("Cannot read serial port: {error}")),
            }
        }
        Err(format!("Timed out waiting for a '{}' line", waiting.text()))
    }

    fn ingest(&mut self, bytes: &[u8], received: Instant) {
        for &byte in bytes {
            if let Some(arrival) = self.line.push(byte, received) {
                self.arrivals.push_back(arrival);
            }
        }
    }
}

#[derive(Default)]
struct Line {
    bytes: [u8; Message::Hello.text().len() + 1],
    len: usize,
    first: Option<Instant>,
}

impl Line {
    fn push(&mut self, byte: u8, received: Instant) -> Option<Arrival> {
        if byte == b'\n' {
            let line = self.bytes.get(..self.len);
            self.len = 0;
            let at = self.first.take()?;
            let line = line?;
            let line = line.strip_suffix(b"\r").unwrap_or(line);
            let message = Message::ALL
                .into_iter()
                .find(|message| line == message.text().as_bytes())?;
            return Some(Arrival { message, at });
        }
        if self.len == 0 {
            self.first = Some(received);
        }
        if self.len < self.bytes.len() {
            self.bytes[self.len] = byte;
        }
        // Mark overlong lines without letting a non-UART stream grow memory.
        self.len = (self.len + 1).min(self.bytes.len() + 1);
        None
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn matches_complete_application_lines_and_uses_the_first_chunk_timestamp() {
        let mut reader = LineReader::default();
        let mut input = std::io::empty();
        let start = Instant::now();
        let end = start + Duration::from_millis(2);
        let deadline = end + LINE_TIMEOUT;
        reader.ingest(b"ROM: long line\r\nhello world!\nhello ", start);
        assert!(reader.arrivals.is_empty());
        reader.ingest(b"world\r", end);
        assert!(reader.arrivals.is_empty());
        reader.ingest(b"\nhello world\n", end);
        for at in [start, end] {
            assert_eq!(
                reader.next(&mut input, deadline, Message::Hello, |message| {
                    message == Message::Hello
                }),
                Ok(Arrival {
                    message: Message::Hello,
                    at,
                })
            );
        }
    }

    #[test]
    fn periodic_startup_and_interleaved_ticks_use_separate_streams() {
        let mut reader = LineReader::default();
        let mut input = std::io::empty();
        let start = Instant::now();
        reader.ingest(b"ready!\nhello world\ntick B\nrea", start);
        reader.ingest(b"dy\r\n", start + Duration::from_millis(1));
        let first = reader
            .next(
                &mut input,
                start + LINE_TIMEOUT,
                Message::Ready,
                |message| message == Message::Ready,
            )
            .unwrap();
        assert_eq!(first.at, start);

        // A reaches its sample count while B is still warming up. The extra A
        // lines and the malformed B line must not affect B's samples.
        for (offset, bytes) in [
            (250, &b"tick A\n"[..]),
            (500, b"tick A\n"),
            (752, b"tick A\n"),
            (1000, b"tick B\r\ntick A\r\n"),
            (1250, b"tick A\n"),
            (1990, b"tick B\n"),
            (2000, b"tick A\ntick B extra\n"),
            (3002, b"tick B\n"),
            (4000, b"tick B\r\n"),
        ] {
            reader.ingest(bytes, start + Duration::from_millis(offset));
        }
        let mut streams = [
            PeriodStream::new(Message::TickA, "A_", 250.0),
            PeriodStream::new(Message::TickB, "B_", 1000.0),
        ];
        collect_periods(&mut reader, &mut input, &mut streams, 2).unwrap();
        for (stream, expected, errors) in [
            (&streams[0], [252.0, 248.0], [2.0, 2.0]),
            (&streams[1], [1012.0, 998.0], [12.0, 2.0]),
        ] {
            assert_eq!(stream.samples.len(), expected.len());
            for (actual, expected) in stream.samples.iter().zip(expected) {
                assert!((actual - expected).abs() < 1e-9);
            }
            for (actual, expected) in stream.absolute_errors().iter().zip(errors) {
                assert!((actual - expected).abs() < 1e-9);
            }
        }
    }

    #[test]
    fn period_streams_time_out_independently() {
        let mut reader = LineReader::default();
        let start = Instant::now();
        reader.ingest(b"tick A\ntick B\n", start);
        for offset in 1..=21 {
            reader.ingest(b"tick A\n", start + Duration::from_millis(offset * 250));
        }
        let mut streams = [
            PeriodStream::new(Message::TickA, "A_", 250.0),
            PeriodStream::new(Message::TickB, "B_", 1000.0),
        ];
        assert_eq!(
            collect_periods(&mut reader, &mut std::io::empty(), &mut streams, 30),
            Err("Timed out waiting for a 'tick B' line".into())
        );
    }

    #[test]
    fn hello_starts_with_the_second_line_after_boot() {
        let mut reader = LineReader::default();
        let start = Instant::now();
        // The startup sample has consumed the line at t=0.
        reader.ingest(b"hello world\n", start + Duration::from_millis(1200));
        reader.ingest(b"hello world\n", start + Duration::from_millis(2200));
        let mut streams = [PeriodStream::new(Message::Hello, "", 1000.0)];
        collect_periods(&mut reader, &mut std::io::empty(), &mut streams, 1).unwrap();
        assert_eq!(streams[0].samples, [1000.0]);
    }

    #[test]
    fn periodic_timing_is_opt_in() {
        let defaults = Options::parse(&[]).unwrap();
        assert!(!defaults.periodic);
        assert_eq!((defaults.startup_samples, defaults.intervals), (20, 30));
        let periodic = Options::parse(&["--periodic", "serial", "--intervals", "2"]).unwrap();
        assert!(periodic.periodic);
        assert_eq!((periodic.port, periodic.intervals), (Some("serial"), 2));
    }

    #[test]
    fn timing_counts_must_be_positive() {
        assert!(Options::parse(&["--intervals", "0"]).is_err());
        assert!(Options::parse(&["--startup"]).is_err());
    }
}
