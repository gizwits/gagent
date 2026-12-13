use serialport::{ClearBuffer, DataBits, FlowControl, Parity, SerialPort, StopBits, TTYPort};
use std::fs;
use std::io;
use std::mem::MaybeUninit;
use std::os::fd::AsRawFd;
use std::os::unix::fs::FileTypeExt;
use std::thread;
use std::time::{Duration, Instant};

pub const DEFAULT_BAUD: u32 = 115_200;
const RESET_PULSE: Duration = Duration::from_millis(100);
const BOOT_STRAP_HOLD: Duration = Duration::from_millis(80);

#[cfg(target_os = "macos")]
const USB_PORT_PREFIXES: &[&str] = &[
    "/dev/cu.usbserial",
    "/dev/cu.slab_usbtouart",
    "/dev/cu.wchusbserial",
    "/dev/cu.usbmodem",
];
#[cfg(not(target_os = "macos"))]
const USB_PORT_PREFIXES: &[&str] = &["/dev/ttyusb", "/dev/ttyacm"];

fn is_usb_port(path: &str) -> bool {
    let path = path.to_ascii_lowercase();
    USB_PORT_PREFIXES
        .iter()
        .any(|prefix| path.starts_with(prefix))
}

pub fn list_ports() -> Result<Vec<String>, String> {
    let entries = fs::read_dir("/dev").map_err(|error| format!("Cannot list /dev: {error}"))?;
    let mut ports = Vec::new();
    for entry in entries {
        let entry = entry.map_err(|error| format!("Cannot list /dev: {error}"))?;
        let path = entry.path();
        let Some(path) = path.to_str() else { continue };
        let is_candidate = if cfg!(target_os = "macos") {
            path.starts_with("/dev/cu.")
        } else {
            is_usb_port(path)
        };
        if is_candidate && entry.file_type().is_ok_and(|kind| kind.is_char_device()) {
            ports.push(path.to_owned());
        }
    }
    ports.sort_unstable();
    Ok(ports)
}

pub fn usb_ports() -> Result<Vec<String>, String> {
    Ok(list_ports()?
        .into_iter()
        .filter(|path| is_usb_port(path))
        .collect())
}

pub fn open(path: &str, baud: u32) -> Result<TTYPort, String> {
    let mut port = serialport::new(path, DEFAULT_BAUD)
        .data_bits(DataBits::Eight)
        .parity(Parity::None)
        .stop_bits(StopBits::One)
        .flow_control(FlowControl::None)
        .preserve_dtr_on_open()
        .timeout(Duration::from_millis(250))
        .open_native()
        .map_err(|error| format!("Cannot open {path}: {error}"))?;
    disable_hangup(&port).map_err(|error| format!("Cannot configure {path}: {error}"))?;
    if baud != DEFAULT_BAUD {
        set_baud_rate(&mut port, path, baud)?;
    }
    Ok(port)
}

pub fn set_baud_rate(port: &mut TTYPort, path: &str, baud: u32) -> Result<(), String> {
    port.set_baud_rate(baud)
        .map_err(|error| format!("Cannot set {path} to {baud} baud: {error}"))
}

fn disable_hangup(port: &TTYPort) -> io::Result<()> {
    let fd = port.as_raw_fd();
    let mut settings = MaybeUninit::uninit();
    // SAFETY: fd belongs to port, and tcgetattr initializes the termios on success.
    if unsafe { libc::tcgetattr(fd, settings.as_mut_ptr()) } == -1 {
        return Err(io::Error::last_os_error());
    }
    let mut settings = unsafe { settings.assume_init() };
    if settings.c_cflag & libc::HUPCL == 0 {
        return Ok(());
    }

    // Closing the port must not pulse DTR or RTS and undo the board's reset.
    settings.c_cflag &= !libc::HUPCL;
    // SAFETY: settings is an initialized termios. Set the standard baud again
    // because some platforms store the library's custom baud outside termios.
    let result = unsafe {
        libc::cfsetispeed(&mut settings, libc::B115200) == 0
            && libc::cfsetospeed(&mut settings, libc::B115200) == 0
            && libc::tcsetattr(fd, libc::TCSANOW, &settings) == 0
    };
    if result {
        Ok(())
    } else {
        Err(io::Error::last_os_error())
    }
}

pub fn enter_download(port: &mut TTYPort) -> Result<(), String> {
    reset(port, ResetMode::Download)
        .map(|_| ())
        .map_err(|error| format!("Cannot enter download mode using DTR/RTS: {error}"))
}

pub fn reset_to_flash(port: &mut TTYPort) -> Result<(), String> {
    reset(port, ResetMode::Flash)
        .map(|_| ())
        .map_err(|error| format!("Cannot reset to flash using DTR/RTS: {error}"))
}

pub fn reset_for_timing(port: &mut TTYPort) -> Result<Instant, String> {
    reset(port, ResetMode::TimedFlash)
        .map_err(|error| format!("Cannot reset for timing using DTR/RTS: {error}"))
}

enum ResetMode {
    Download,
    Flash,
    TimedFlash,
}

fn reset(port: &mut TTYPort, mode: ResetMode) -> io::Result<Instant> {
    let pulse = (|| {
        // RTS pulls EN low. Switching to DTR releases EN while holding GPIO9 low.
        set_lines(port, libc::TIOCM_RTS)?;
        thread::sleep(RESET_PULSE);
        match mode {
            ResetMode::Download => {
                set_lines(port, libc::TIOCM_DTR)?;
                thread::sleep(BOOT_STRAP_HOLD);
            }
            ResetMode::TimedFlash => port.clear(ClearBuffer::Input).map_err(io::Error::other)?,
            ResetMode::Flash => {}
        }
        Ok(())
    })();
    // Also release the lines if an intermediate operation failed.
    let release_requested = Instant::now();
    let release = set_lines(port, 0);
    pulse.and(release).map(|()| release_requested)
}

fn set_lines(port: &TTYPort, lines: libc::c_int) -> io::Result<()> {
    // SAFETY: TIOCMSET takes a pointer to a c_int mask. This changes both lines
    // in one operation, so EN is not released before the boot strap is active.
    if unsafe { libc::ioctl(port.as_raw_fd(), libc::TIOCMSET as _, &lines) } == -1 {
        return Err(io::Error::last_os_error());
    }
    Ok(())
}
