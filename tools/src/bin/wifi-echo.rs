use std::env;
use std::io;
use std::net::{Ipv4Addr, UdpSocket};
use std::process::ExitCode;

const PORT: u16 = 45550;
const REQUEST_LEN: usize = 16;

fn serve(ip: Ipv4Addr) -> io::Result<()> {
    let socket = UdpSocket::bind((ip, PORT))?;
    println!("WIFI ECHO_LISTEN addr={}", socket.local_addr()?);
    let mut packet = [0; REQUEST_LEN + 1];
    loop {
        let (len, source) = socket.recv_from(&mut packet)?;
        if len != REQUEST_LEN || &packet[..4] != b"GAGT" {
            continue;
        }
        socket.send_to(&packet[..len], source)?;
        println!(
            "WIFI ECHO_SENT peer={source} bytes={len} nonce={:02x}{:02x}{:02x}{:02x}",
            packet[4], packet[5], packet[6], packet[7]
        );
    }
}

fn main() -> ExitCode {
    let args: Vec<_> = env::args().skip(1).collect();
    let [address] = args.as_slice() else {
        eprintln!("Usage: wifi-echo MAC_IPV4");
        return ExitCode::FAILURE;
    };
    let Ok(ip) = address.parse::<Ipv4Addr>() else {
        eprintln!("Expected the Mac's local IPv4 address");
        return ExitCode::FAILURE;
    };
    if ip.is_unspecified() || ip.is_multicast() || ip.is_broadcast() {
        eprintln!("Expected a unicast interface address");
        return ExitCode::FAILURE;
    }
    match serve(ip) {
        Ok(()) => ExitCode::SUCCESS,
        Err(error) => {
            eprintln!("UDP echo failed on {ip}:{PORT}: {error}");
            ExitCode::FAILURE
        }
    }
}
