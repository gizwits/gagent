use std::io::{self, Write};
use std::net::{Ipv4Addr, SocketAddr, TcpListener, TcpStream};
use std::path::Path;
use std::process::{Command, Stdio};
use std::thread;
use std::time::{Duration, Instant};

const VERSION: &str = "esp-emu 1.3.0";
const EXPECTED_ROUNDS: [&str; 4] = [
    "I2C addr 0x76: ACK",
    "I2C reg 0xd0: 0x60",
    "I2C addr 0x76: ACK",
    "I2C reg 0xd0: 0x60",
];

fn connect(address: SocketAddr) -> io::Result<TcpStream> {
    let deadline = Instant::now() + Duration::from_secs(2);
    loop {
        match TcpStream::connect(address) {
            Err(err)
                if err.kind() == io::ErrorKind::ConnectionRefused && Instant::now() < deadline =>
            {
                thread::sleep(Duration::from_millis(10));
            }
            result => return result,
        }
    }
}

fn wire_fixture(address: SocketAddr) -> io::Result<TcpStream> {
    let mut socket = connect(address)?;
    socket.set_write_timeout(Some(Duration::from_secs(1)))?;

    // The v1.3.0 co-simulation protocol frames each protobuf EmulatorMessage
    // with its little-endian u32 length. The fixture registers GPIO4, GPIO5 and EN.
    // https://github.com/espressif/esp-emulator/blob/v1.3.0/proto/esp_cosim.proto
    let register = [
        0x22, 13, 0x08, 1, // Register, protocol version 1
        0x1a, 4, 0x0a, 2, 0x08, 0x30, // GpioClaim.drive_pins = (1 << 4) | (1 << 5)
        0x1a, 3, 0x9a, 1, 0, // EnClaim
    ];
    let sda_high = [0x32, 4, 0x08, 4, 0x10, 1]; // GpioDrive { pin: 4, level: true }
    let scl_high = [0x32, 4, 0x08, 5, 0x10, 1]; // GpioDrive { pin: 5, level: true }
    let assert_reset = [0x92, 2, 0]; // EnDrive { level: false }
    let release_reset = [0x92, 2, 2, 0x08, 1]; // EnDrive { level: true }

    let mut frames = Vec::new();
    // Configure the GPIO inputs while EN is low, then boot with both lines high.
    for payload in [
        register.as_slice(),
        &assert_reset,
        &sda_high,
        &scl_high,
        &release_reset,
    ] {
        frames.extend_from_slice(&(payload.len() as u32).to_le_bytes());
        frames.extend_from_slice(payload);
    }
    socket.write_all(&frames)?;
    Ok(socket)
}

pub fn run(emulator: &str, image: &str) -> Result<(), String> {
    if !Path::new(image).is_file() {
        return Err(format!("Expected a firmware image at {image}"));
    }
    let emulator_error = |err| format!("Cannot start {emulator}: {err}. Use esp-emu v1.3.0.");
    let version = Command::new(emulator)
        .env("ESP_EMU_DISABLE_AUTOUPDATES", "1")
        .arg("--version")
        .output()
        .map_err(emulator_error)?;
    if !version.status.success() || String::from_utf8_lossy(&version.stdout).trim() != VERSION {
        return Err(format!("Expected {VERSION} at {emulator}"));
    }

    // Pick a free port for the emulator's loopback-only co-simulation listener.
    let address = TcpListener::bind((Ipv4Addr::LOCALHOST, 0))
        .and_then(|listener| listener.local_addr())
        .map_err(|err| format!("Cannot select a loopback port for I2C simulation: {err}"))?;
    let mut child = Command::new(emulator)
        .env("ESP_EMU_DISABLE_AUTOUPDATES", "1")
        .args(["--chip", "esp32c3", "--firmware", image])
        .args(["--i2c-dev", "0:0x76,reg=0xd0=0x60"])
        .args(["--cosim-tcp", &address.to_string()])
        .args(["--console", "uart0", "--net", "user,net=10.0.2.0/24"])
        .args(["--timeout", "4s"])
        .stdin(Stdio::null())
        .stdout(Stdio::piped())
        .stderr(Stdio::piped())
        .spawn()
        .map_err(emulator_error)?;

    let fixture = wire_fixture(address);
    if fixture.is_err() {
        let _ = child.kill();
    }
    let output = child.wait_with_output().map_err(|err| err.to_string())?;
    let uart = String::from_utf8_lossy(&output.stdout);
    let emulator_log = String::from_utf8_lossy(&output.stderr);

    // The initial boot can print a partial UART line before the fixture resets it.
    let boot_start = uart.rfind("ESP-ROM:").unwrap_or(0);
    let boot_uart = &uart[boot_start..];
    println!("{image} ({VERSION}, virtual UART0)");
    if fixture.is_ok() && output.status.success() {
        print!("{boot_uart}");
    } else {
        print!("{uart}");
    }
    fixture.map_err(|err| format!("Cannot wire emulated GPIO4/5: {err}\n{emulator_log}"))?;
    if !output.status.success() {
        return Err(format!(
            "{emulator} exited with {}\n{emulator_log}",
            output.status
        ));
    }
    let lines: Vec<_> = boot_uart.lines().collect();
    if !lines
        .windows(EXPECTED_ROUNDS.len())
        .any(|lines| lines == EXPECTED_ROUNDS)
    {
        return Err("Expected two consecutive ACK and register 0xd0 = 0x60 rounds in 4s".into());
    }
    Ok(())
}
