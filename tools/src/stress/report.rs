use super::*;
use crate::cli::hex;
use std::collections::BTreeSet;

#[derive(Clone, Copy, Debug, PartialEq)]
enum Reply {
    Wrong,
    OnTime,
    Late,
    Duplicate,
}

impl Reply {
    fn name(self) -> &'static str {
        match self {
            Self::Wrong => "wrong",
            Self::OnTime => "ok",
            Self::Late => "late",
            Self::Duplicate => "duplicate",
        }
    }
}

struct Assessment {
    seq: Option<u32>,
    status: Reply,
    reordered: bool,
}

struct Responses<'a> {
    requests: &'a [Request],
    matched: Vec<Option<(&'a Line, Reply)>>,
    highest: u32,
}

impl<'a> Responses<'a> {
    fn new(requests: &'a [Request]) -> Self {
        Self {
            requests,
            matched: vec![None; requests.len()],
            highest: 0,
        }
    }

    fn classify(&mut self, line: &'a Line) -> Assessment {
        // Keep the alleged sequence even when the remainder of the line is wrong.
        let seq = line
            .bytes
            .strip_prefix(b"OK ")
            .and_then(|bytes| bytes.get(..8))
            .and_then(sequence);
        let mut assessment = Assessment {
            seq,
            status: Reply::Wrong,
            reordered: false,
        };
        let Some(seq) = seq else { return assessment };
        let index = seq.wrapping_sub(1) as usize;
        let Some(request) = self.requests.get(index) else {
            return assessment;
        };
        let Some(start) = request.start else {
            return assessment;
        };
        if !request.fully_written()
            || line.first < start
            || line.bytes.len() + 1 != RESPONSE_BYTES
            || line.bytes != response_bytes(seq).as_bytes()
        {
            return assessment;
        }
        if self.matched[index].is_some() {
            assessment.status = Reply::Duplicate;
            return assessment;
        }
        assessment.status = if line.end >= start + REPLY_TIMEOUT {
            Reply::Late
        } else {
            Reply::OnTime
        };
        assessment.reordered = seq < self.highest;
        self.highest = self.highest.max(seq);
        self.matched[index] = Some((line, assessment.status));
        assessment
    }
}

fn ns(stamp: Instant, zero: Instant) -> u64 {
    stamp.duration_since(zero).as_nanos() as u64
}

fn optional_ns(stamp: Option<Instant>, zero: Instant) -> String {
    stamp
        .map(|time| ns(time, zero).to_string())
        .unwrap_or_default()
}

fn phase_name(phase: Phase) -> &'static str {
    match phase {
        Phase::Load => "load",
        Phase::Recovery => "recovery",
    }
}

fn window_name(w: Windows, time: Instant) -> &'static str {
    if time < w.ready {
        "boot"
    } else if time < w.start {
        "settle"
    } else if time < w.stop {
        "load"
    } else if time < w.recovery {
        "drain"
    } else if time < w.end {
        "recovery"
    } else {
        "after"
    }
}

fn request_phase(requests: &[Request], seq: Option<u32>) -> Option<Phase> {
    requests
        .get(seq?.wrapping_sub(1) as usize)
        .map(|request| request.phase)
}

fn ms(value: Duration) -> f64 {
    value.as_secs_f64() * 1000.0
}

fn percentile(sorted: &[f64], percent: usize) -> f64 {
    sorted[(sorted.len() * percent).div_ceil(100) - 1]
}

fn latency(name: &str, mut values: Vec<f64>) {
    if values.is_empty() {
        eprintln!("{name}: n=0");
        return;
    }
    values.sort_unstable_by(f64::total_cmp);
    let n = values.len();
    let median = (values[(n - 1) / 2] + values[n / 2]) / 2.0;
    let p95 = percentile(&values, 95);
    let p99 = percentile(&values, 99);
    let max = values[n - 1];
    eprintln!(
        "{name}: n={n} median_ms={median:.6} p95_ms={p95:.6} p99_ms={p99:.6} max_ms={max:.6}"
    );
}

#[derive(Default)]
struct ReplyCounts {
    wrong: usize,
    duplicate: usize,
    reordered: usize,
}

struct BeatSummary {
    missing: usize,
    received_outside: usize,
}

fn summarize_beat(
    tag: &str,
    lane: u8,
    samples: &[(u32, Instant)],
    ready: Instant,
    start: Instant,
    stop: Instant,
) -> BeatSummary {
    let period_ms = if lane == b'A' { 250 } else { 1000 };
    let period_ns = period_ms * 1_000_000;
    let start_seq = ns(start, ready).div_ceil(period_ns) as u32;
    let stop_seq = ns(stop, ready).div_ceil(period_ns) as u32;
    let mut observed = BTreeSet::new();
    let mut outside = BTreeSet::new();
    let mut previous = None;
    let mut gaps = 0_u64;
    let mut longest: f64 = 0.0;
    let mut errors = Vec::new();
    for &(seq, end) in samples {
        if !(start..stop).contains(&end) {
            outside.insert(seq);
            continue;
        }
        observed.insert(seq);
        if let Some((before, earlier)) = previous {
            let interval = ms(end - earlier);
            longest = longest.max(interval);
            if seq == before + 1 {
                errors.push(interval - period_ms as f64);
            } else if seq > before {
                gaps += u64::from(seq - before - 1);
            }
        }
        previous = Some((seq, end));
    }
    let missing = (start_seq..stop_seq)
        .filter(|seq| !observed.contains(seq) && !outside.contains(seq))
        .count();
    let received_outside = (start_seq..stop_seq)
        .filter(|seq| !observed.contains(seq) && outside.contains(seq))
        .count();
    let mut absolute: Vec<_> = errors.iter().map(|value| value.abs()).collect();
    absolute.sort_unstable_by(f64::total_cmp);
    let error_stats = if absolute.is_empty() {
        "abs_p95_ms=NA abs_max_ms=NA peak_to_peak_ms=NA".into()
    } else {
        let p95 = percentile(&absolute, 95);
        let max = absolute[absolute.len() - 1];
        let (min_error, max_error) = errors
            .iter()
            .fold((f64::INFINITY, f64::NEG_INFINITY), |(lo, hi), &error| {
                (lo.min(error), hi.max(error))
            });
        format!(
            "abs_p95_ms={p95:.6} abs_max_ms={max:.6} peak_to_peak_ms={:.6}",
            max_error - min_error
        )
    };
    eprintln!(
        "{tag}_{}: expected={} observed={} missing={missing} outside={received_outside} gaps={gaps} longest_ms={longest:.6} intervals={} {error_stats}",
        char::from(lane), stop_seq - start_seq, observed.len(), errors.len(),
    );
    BeatSummary {
        missing,
        received_outside,
    }
}

fn metadata(out: &mut impl Write, name: &str, value: impl std::fmt::Display) -> io::Result<()> {
    writeln!(out, "meta,{name},,,,,,,,,,,{value},")
}

pub(super) fn emit(
    out: &mut impl Write,
    zero: Instant,
    options: &Options<'_>,
    baud: u32,
    trace: &Trace,
    requests: &[Request],
) -> io::Result<Result<(), String>> {
    writeln!(out, "event,phase,seq,lane,planned_ns,write_start_ns,write_end_ns,first_ns,end_ns,bytes,status,flags,value,hex")?;
    metadata(out, "version", 1)?;
    metadata(out, "load", options.load.name())?;
    metadata(out, "baud", baud)?;
    metadata(
        out,
        "transport",
        if options.socket { "qemu_socket" } else { "tty" },
    )?;
    metadata(out, "seconds", options.seconds)?;
    metadata(out, "per_second", options.load.schedule(baud).0)?;
    if let Some(until) = trace.observed_until {
        metadata(out, "actual_capture_end_ns", ns(until, zero))?;
    }
    if let Some(error) = &trace.error {
        metadata(out, "capture_error_hex", hex(error.as_bytes()))?;
    }
    for (stamp, bytes) in &trace.batches {
        let phase = trace.windows.map_or("boot", |w| window_name(w, *stamp));
        writeln!(
            out,
            "read,{phase},,,,,,,{},{},,,,{}",
            ns(*stamp, zero),
            bytes.len(),
            hex(bytes)
        )?;
    }
    let Some(w) = trace.windows else {
        return Ok(Err(trace
            .error
            .clone()
            .unwrap_or_else(|| "UART did not reach ready".into())));
    };
    metadata(out, "ready_ns", ns(w.ready, zero))?;
    metadata(out, "load_start_ns", ns(w.start, zero))?;
    metadata(out, "load_stop_ns", ns(w.stop, zero))?;
    metadata(out, "recovery_start_ns", ns(w.recovery, zero))?;
    metadata(out, "observation_stop_ns", ns(w.end, zero))?;
    let mut responses = Responses::new(requests);
    let mut scores = ReplyCounts::default();
    let mut recovery_wrong = 0;
    let mut malformed_beat = 0;
    let mut restarts = 0;
    let mut beats = [Vec::new(), Vec::new()];
    let mut load_rx = 0;
    for line in &trace.lines {
        let phase = window_name(w, line.end);
        let first = ns(line.first, zero);
        let end = ns(line.end, zero);
        let len = line.bytes.len() + 1;
        let data = hex(&line.bytes);
        if line.end >= w.end || line.end <= w.ready {
            continue;
        }
        if line.body() == Some(b"ready") {
            restarts += 1;
            writeln!(
                out,
                "restart,{phase},,,,,,{first},{end},{len},unexpected,,,{data}0a"
            )?;
        } else if let Some((lane, seq)) = line.body().and_then(parse_beat) {
            beats[usize::from(lane == b'B')].push((seq, line.end));
            writeln!(
                out,
                "beat,{phase},{seq},{},,,,{first},{end},{len},ok,,,{}0a",
                char::from(lane),
                data
            )?;
        } else if line.bytes.starts_with(b"tick ") {
            malformed_beat += 1;
            writeln!(
                out,
                "beat,{phase},,,,,,{first},{end},{len},wrong,,,{data}0a"
            )?;
        } else {
            let reply = responses.classify(line);
            let recovery = request_phase(requests, reply.seq)
                .map_or(phase == "recovery", |phase| phase == Phase::Recovery);
            if recovery {
                recovery_wrong += usize::from(reply.status != Reply::OnTime || reply.reordered);
            } else {
                scores.wrong += usize::from(reply.status == Reply::Wrong);
                scores.duplicate += usize::from(reply.status == Reply::Duplicate);
                scores.reordered += usize::from(reply.reordered);
            }
            load_rx += usize::from(phase == "load") * len;
            let seq = reply.seq.map(|seq| seq.to_string()).unwrap_or_default();
            let flags = if reply.reordered { "reordered" } else { "" };
            writeln!(
                out,
                "response,{phase},{seq},,,,,{first},{end},{len},{},{flags},,{}0a",
                reply.status.name(),
                data
            )?;
        }
    }
    let mut load_sent = 0;
    let mut actual_load_sent = 0;
    let mut load_written = 0;
    let mut load_on_time = 0;
    let mut load_in_window = 0;
    let mut load_late = 0;
    let mut load_missing = 0;
    let mut load_host = 0;
    let mut recovery_ok = 0;
    let mut send_delay = Vec::new();
    let mut send_time = Vec::new();
    let mut first_latency = Vec::new();
    let mut line_latency = Vec::new();
    for (request, matched) in requests.iter().zip(responses.matched) {
        let status = match matched {
            Some((_, reply)) => reply.name(),
            None if request.fully_written() => "missing",
            None if request.start.is_none() => "host_skipped",
            None => "host_error",
        };
        let flags = if matches!(status, "missing" | "late") {
            "timeout"
        } else {
            ""
        };
        let phase = phase_name(request.phase);
        let seq = request.seq;
        let planned = ns(request.planned, zero);
        let start = optional_ns(request.start, zero);
        let end = optional_ns(request.end, zero);
        let first = optional_ns(matched.map(|(line, _)| line.first), zero);
        let line_end = optional_ns(matched.map(|(line, _)| line.end), zero);
        let error = request
            .write_error
            .map(|error| format!("{error:?}"))
            .unwrap_or_default();
        writeln!(out, "request,{phase},{seq},,{planned},{start},{end},{first},{line_end},{},{status},{flags},{error},{}",
            request.written, hex(request_bytes(seq).as_bytes()))?;
        if request.phase == Phase::Recovery {
            recovery_ok += usize::from(status == "ok");
            continue;
        }
        load_sent += 1;
        load_written += request.written;
        load_host += usize::from(!request.fully_written());
        load_late += usize::from(status == "late");
        load_missing += usize::from(status == "missing");
        if let Some((start, end)) = request.start.zip(request.end) {
            send_delay.push(ms(start - request.planned));
            send_time.push(ms(end - start));
            actual_load_sent += usize::from(request.fully_written() && end < w.stop);
            if let Some((line, Reply::OnTime)) = matched {
                load_on_time += 1;
                load_in_window += usize::from((w.start..w.stop).contains(&line.end));
                first_latency.push(ms(line.first - start));
                line_latency.push(ms(line.end - start));
            }
        }
    }
    let seconds = f64::from(options.seconds);
    let (per_second, _) = options.load.schedule(baud);
    let load_wire_rx: usize = trace
        .batches
        .iter()
        .filter(|(stamp, _)| (w.start..w.stop).contains(stamp))
        .map(|(_, bytes)| bytes.len())
        .sum();
    eprintln!(
        "load={}: planned={load_sent} planned_tx_bytes={} planned_rate={per_second}/s fully_written={} fully_written_in_window={actual_load_sent} accepted_tx_bytes={load_written} accepted_tx_bytes_per_s={:.3} accepted_requests_in_window_per_s={:.3} rx_cli_bytes_in_window={load_rx} rx_cli_bytes_per_s={:.3} rx_wire_bytes_in_window={load_wire_rx} rx_wire_bytes_per_s={:.3} host_failures={load_host}",
        options.load.name(), load_sent * REQUEST_BYTES, load_sent - load_host,
        load_written as f64 / seconds, actual_load_sent as f64 / seconds,
        load_rx as f64 / seconds, load_wire_rx as f64 / seconds,
    );
    eprintln!(
        "cli: ok={load_on_time} ok_in_window={load_in_window} ok_per_s={:.3} ok_in_window_per_s={:.3} timeout={} late={load_late} missing={load_missing} wrong={} duplicate={} reordered={}",
        load_on_time as f64 / seconds, load_in_window as f64 / seconds,
        load_late + load_missing, scores.wrong, scores.duplicate, scores.reordered,
    );
    latency("write_start_delay", send_delay);
    latency("write_call_time", send_time);
    latency("reply_first", first_latency);
    latency("reply_line", line_latency);
    let mut load_beat_misses = 0;
    let mut recovery_beat_misses = 0;
    for (index, samples) in beats.iter().enumerate() {
        let lane = b'A' + index as u8;
        let load = summarize_beat("load", lane, samples, w.ready, w.start, w.stop);
        let recovery = summarize_beat("recovery", lane, samples, w.ready, w.recovery, w.end);
        load_beat_misses += load.missing;
        recovery_beat_misses += recovery.missing + recovery.received_outside;
    }
    eprintln!("recovery: cli={recovery_ok}/{RECOVERY_COUNT} bad_replies={recovery_wrong} beat_misses={recovery_beat_misses} malformed_beat={malformed_beat} restarts={restarts}");
    if let Some(error) = &trace.error {
        return Ok(Err(format!("UART capture interrupted: {error}")));
    }
    if recovery_ok != RECOVERY_COUNT || recovery_wrong + recovery_beat_misses + restarts != 0 {
        return Ok(Err(
            "UART CLI or periodic tasks did not pass the recovery window".into(),
        ));
    }
    if options.load == Load::Rate(25)
        && load_late
            + load_missing
            + scores.wrong
            + scores.duplicate
            + scores.reordered
            + load_beat_misses
            + malformed_beat
            + load_host
            != 0
    {
        return Ok(Err(
            "25% trial had a CLI, beat, or host transmission failure".into(),
        ));
    }
    Ok(Ok(()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reconciles_late_missing_wrong_duplicate_and_out_of_order_across_read_batches() {
        let start = Instant::now();
        let mut lines = Lines::default();
        let good = response_bytes(2) + "\n";
        let wrong = response_bytes(1).replace("ABCDEF", "XBCDEF") + "\n";
        let late = response_bytes(1) + "\n";
        lines.ingest(&good.as_bytes()[..9], start + Duration::from_millis(2));
        lines.ingest(
            &[&good.as_bytes()[9..], wrong.as_bytes(), good.as_bytes()].concat(),
            start + Duration::from_millis(4),
        );
        lines.ingest(late.as_bytes(), start + Duration::from_millis(1001));
        let good = lines.pop().unwrap();
        let wrong = lines.pop().unwrap();
        let duplicate = lines.pop().unwrap();
        let late = lines.pop().unwrap();
        let requests: Vec<_> = (1..=3)
            .map(|seq| Request {
                seq,
                phase: Phase::Load,
                planned: start,
                start: Some(start),
                end: Some(start),
                written: REQUEST_BYTES,
                write_error: None,
            })
            .collect();
        let mut results = Responses::new(&requests);
        assert_eq!(results.classify(&good).status, Reply::OnTime);
        assert_eq!(results.classify(&wrong).status, Reply::Wrong);
        assert_eq!(results.classify(&duplicate).status, Reply::Duplicate);
        let late_match = results.classify(&late);
        assert_eq!(late_match.status, Reply::Late);
        assert!(late_match.reordered);
        assert!(results.matched[2].is_none());
        assert_eq!(good.first, start + Duration::from_millis(2));
        assert_eq!(good.end, wrong.first);
        assert_eq!(request_bytes(1).len(), REQUEST_BYTES);
        assert_eq!(response_bytes(1).len() + 1, RESPONSE_BYTES);
    }

    #[test]
    fn matches_the_two_boards_wire_rates() {
        let rates = |baud| [25, 60, 90].map(|load| Load::Rate(load).schedule(baud).0);
        assert_eq!(rates(115200), [76, 182, 273]);
        assert_eq!(rates(74880), [49, 118, 177]);
    }
}
