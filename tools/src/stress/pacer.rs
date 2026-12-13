use std::thread;
use std::time::Instant;

#[cfg(target_os = "macos")]
use std::io::{self, ErrorKind};
#[cfg(target_os = "macos")]
use std::os::fd::{AsRawFd, FromRawFd, OwnedFd};

pub(super) struct Pacer {
    #[cfg(target_os = "macos")]
    queue: Option<OwnedFd>,
}

impl Pacer {
    pub(super) fn new() -> Self {
        Self {
            #[cfg(target_os = "macos")]
            queue: match timer_queue() {
                Ok(queue) => Some(queue),
                Err(error) => {
                    eprintln!("Cannot open low-coalescing timer: {error}");
                    None
                }
            },
        }
    }

    pub(super) fn wait_until(&mut self, deadline: Instant) {
        while let Some(remaining) = deadline.checked_duration_since(Instant::now()) {
            if remaining.is_zero() {
                break;
            }
            #[cfg(target_os = "macos")]
            if let Some(queue) = &self.queue {
                match wait_once(queue, remaining.as_nanos() as libc::intptr_t) {
                    Ok(()) => continue,
                    Err(error) if error.kind() == ErrorKind::Interrupted => continue,
                    Err(error) => {
                        eprintln!("Cannot use low-coalescing timer: {error}");
                        self.queue = None;
                        continue;
                    }
                }
            }
            thread::sleep(remaining);
        }
    }
}

#[cfg(target_os = "macos")]
fn timer_queue() -> io::Result<OwnedFd> {
    // SAFETY: kqueue has no arguments and returns a newly owned fd on success.
    let fd = unsafe { libc::kqueue() };
    if fd < 0 {
        return Err(io::Error::last_os_error());
    }
    // SAFETY: A successful kqueue call returned a valid fd owned by this function.
    Ok(unsafe { OwnedFd::from_raw_fd(fd) })
}

#[cfg(target_os = "macos")]
fn wait_once(queue: &OwnedFd, nanoseconds: libc::intptr_t) -> io::Result<()> {
    let change = libc::kevent {
        ident: 1,
        filter: libc::EVFILT_TIMER,
        flags: libc::EV_ADD | libc::EV_ONESHOT,
        fflags: libc::NOTE_NSECONDS | libc::NOTE_CRITICAL,
        data: nanoseconds,
        udata: std::ptr::null_mut(),
    };
    let mut event = std::mem::MaybeUninit::<libc::kevent>::uninit();
    // SAFETY: Both pointers address one kevent. kevent initializes event when it returns 1.
    match unsafe {
        libc::kevent(
            queue.as_raw_fd(),
            &change,
            1,
            event.as_mut_ptr(),
            1,
            std::ptr::null(),
        )
    } {
        -1 => Err(io::Error::last_os_error()),
        1 => {
            // SAFETY: One complete event was returned.
            let event = unsafe { event.assume_init() };
            if event.flags & libc::EV_ERROR != 0 {
                return Err(io::Error::from_raw_os_error(event.data as i32));
            }
            Ok(())
        }
        _ => Err(io::Error::other("No event returned by the timer")),
    }
}
