#import <AppKit/AppKit.h>
#import <CoreBluetooth/CoreBluetooth.h>

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

enum {
    RESET_HOLD_MS = 500,
    RESET_QUIET_MS = 250,
    BETWEEN_RESETS_MS = 400,
    DEFAULT_TIMEOUT_MS = 5000,
    DEFAULT_SAMPLES = 20,
};

typedef NS_ENUM(NSUInteger, Phase) {
    AwaitingBluetooth,
    AwaitingWarmup,
    HoldingReset,
    AwaitingAdvertisement,
    BetweenResets,
};

static uint64_t now_ns(void)
{
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static dispatch_time_t after_ms(unsigned ms)
{
    return dispatch_time(DISPATCH_TIME_NOW, (int64_t)ms * NSEC_PER_MSEC);
}

static int set_lines(int fd, int lines)
{
    return ioctl(fd, TIOCMSET, &lines);
}

static bool configure_serial(int fd)
{
    struct termios settings;
    if (ioctl(fd, TIOCEXCL) == -1 || tcgetattr(fd, &settings) == -1) {
        return false;
    }
    cfmakeraw(&settings);
    settings.c_cflag = (settings.c_cflag & ~HUPCL) | CLOCAL | CREAD;
    return tcsetattr(fd, TCSANOW, &settings) == 0 && set_lines(fd, 0) == 0;
}

static unsigned positive_number(NSString *text, unsigned maximum)
{
    const char *value = text.UTF8String;
    char *end;
    errno = 0;
    unsigned long number = strtoul(value, &end, 10);
    return end != value && !*end && !errno && number >= 1 && number <= maximum ? (unsigned)number : 0;
}

@interface Timing : NSObject <CBCentralManagerDelegate>
- (instancetype)initWithMode:(NSString *)mode name:(NSString *)name port:(NSString *)port
                         csv:(NSString *)csv samples:(unsigned)samples timeout:(unsigned)timeout;
- (void)start;
@end

@implementation Timing {
    NSString *_mode;
    NSString *_name;
    NSString *_port;
    NSString *_csvPath;
    unsigned _samples;
    unsigned _timeout;
    CBCentralManager *_central;
    CBUUID *_service;
    id _activity;
    dispatch_source_t _interrupt;
    dispatch_source_t _terminate;
    Phase _phase;
    NSUUID *_peer;
    int _fd;
    FILE *_csv;
    bool _resetAsserted;
    unsigned _sample;
    unsigned _timeouts;
    uint64_t _assertion;
    uint64_t _release;
    uint64_t _releaseDone;
    uint64_t _lastDuringReset;
}

- (instancetype)initWithMode:(NSString *)mode name:(NSString *)name port:(NSString *)port
                         csv:(NSString *)csv samples:(unsigned)samples timeout:(unsigned)timeout
{
    self = [super init];
    if (self) {
        _mode = mode;
        _name = name;
        _port = port;
        _csvPath = csv;
        _samples = samples;
        _timeout = timeout;
        _fd = -1;
        _service = [CBUUID UUIDWithString:@"180D"];
    }
    return self;
}

- (void)finish:(int)status
{
    if (_central.isScanning) {
        [_central stopScan];
    }
    if (_fd != -1) {
        if (_resetAsserted && set_lines(_fd, 0) == -1) {
            perror("release EN");
            status = 1;
        }
        close(_fd);
    }
    if (_csv && fclose(_csv) != 0) {
        perror("close CSV");
        status = 1;
    }
    if (_activity) {
        [NSProcessInfo.processInfo endActivity:_activity];
    }
    exit(status);
}

- (void)fail:(NSString *)detail
{
    fprintf(stderr, "%s\n", detail.UTF8String);
    [self finish:1];
}

- (dispatch_source_t)stopOnSignal:(int)signum
{
    signal(signum, SIG_IGN);
    dispatch_source_t source = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL,
                                                       (uintptr_t)signum, 0, dispatch_get_main_queue());
    __weak Timing *weakSelf = self;
    dispatch_source_set_event_handler(source, ^{
        [weakSelf finish:128 + signum];
    });
    dispatch_activate(source);
    return source;
}

- (void)start
{
    _interrupt = [self stopOnSignal:SIGINT];
    _terminate = [self stopOnSignal:SIGTERM];
    _activity = [NSProcessInfo.processInfo beginActivityWithOptions:NSActivityUserInitiated
                                                            reason:@"Measure board BLE advertising"];
    _central = [[CBCentralManager alloc] initWithDelegate:self queue:dispatch_get_main_queue()
                                                   options:@{CBCentralManagerOptionShowPowerAlertKey: @NO}];
    dispatch_after(after_ms(120000), dispatch_get_main_queue(), ^{
        if (self->_phase == AwaitingBluetooth) {
            [self fail:@"Timed out waiting for the macOS Bluetooth controller or Bluetooth consent."];
        }
    });
}

- (void)centralManagerDidUpdateState:(CBCentralManager *)central
{
    switch (central.state) {
    case CBManagerStateUnknown:
    case CBManagerStateResetting:
        return;
    case CBManagerStatePoweredOn:
        break;
    case CBManagerStateUnauthorized:
        [self fail:@"Bluetooth access denied. In macOS System Settings > Privacy & Security > Bluetooth, allow GAgent BLE Timing."];
        return;
    default:
        [self fail:[NSString stringWithFormat:@"Bluetooth controller is unavailable (state %ld).", (long)central.state]];
        return;
    }
    if (_phase != AwaitingBluetooth) {
        return;
    }
    printf("bluetooth_state=powered_on authorization=%ld\n", (long)CBManager.authorization);
    fflush(stdout);
    if ([_mode isEqualToString:@"authorize"]) {
        [self finish:0];
        return;
    }
    if (_port) {
        _fd = open(_port.fileSystemRepresentation, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
        if (_fd == -1 || !configure_serial(_fd)) {
            [self fail:[NSString stringWithFormat:@"Open/configure UART %@: %s", _port, strerror(errno)]];
            return;
        }
        _csv = fopen(_csvPath.fileSystemRepresentation, "wx");
        if (!_csv) {
            [self fail:[NSString stringWithFormat:@"Create %@: %s", _csvPath, strerror(errno)]];
            return;
        }
        fputs("sample,status,reset_assert_ns,reset_release_ns,reset_release_done_ns,advertisement_ns,delay_ms,rssi_dbm\n", _csv);
        fflush(_csv);
    }
    _phase = AwaitingWarmup;
    [central scanForPeripheralsWithServices:@[_service]
                                     options:@{CBCentralManagerScanOptionAllowDuplicatesKey: @YES}];
    dispatch_after(after_ms(_timeout), dispatch_get_main_queue(), ^{
        if (self->_phase == AwaitingWarmup) {
            [self fail:@"No matching connectable name and service 180D detected before any measured reset."];
        }
    });
}

- (void)beginReset
{
    _phase = HoldingReset;
    _lastDuringReset = 0;
    _sample++;
    _assertion = now_ns();
    // The ESP development board drives EN low when only RTS is asserted.
    if (set_lines(_fd, TIOCM_RTS) == -1) {
        [self fail:[NSString stringWithFormat:@"Assert EN reset: %s", strerror(errno)]];
        return;
    }
    _resetAsserted = true;
    dispatch_after(after_ms(RESET_HOLD_MS), dispatch_get_main_queue(), ^{
        [self releaseReset];
    });
}

- (void)releaseReset
{
    // Continuous scanning plus a quiet period with EN low rejects buffered reports
    // near reset release and detects a competing advertisement with the same identity.
    if (_lastDuringReset && now_ns() - _lastDuringReset < RESET_QUIET_MS * NSEC_PER_MSEC) {
        [self fail:@"A matching advertisement was reported near the end of reset hold; no latency was scored."];
        return;
    }
    _release = now_ns();
    if (set_lines(_fd, 0) == -1) {
        [self fail:[NSString stringWithFormat:@"Release EN reset: %s", strerror(errno)]];
        return;
    }
    _releaseDone = now_ns();
    _resetAsserted = false;
    _phase = AwaitingAdvertisement;
    const unsigned sample = _sample;
    dispatch_after(after_ms(_timeout), dispatch_get_main_queue(), ^{
        if (self->_phase == AwaitingAdvertisement && self->_sample == sample) {
            [self recordAdvertisementAt:0 rssi:0];
        }
    });
}

- (void)recordAdvertisementAt:(uint64_t)observed rssi:(int)rssi
{
    _phase = BetweenResets;
    if (observed) {
        fprintf(_csv, "%u,ok,%llu,%llu,%llu,%llu,%.3f,%d\n", _sample,
                _assertion, _release, _releaseDone, observed,
                (double)(observed - _release) / NSEC_PER_MSEC, rssi);
    } else {
        _timeouts++;
        fprintf(_csv, "%u,timeout,%llu,%llu,%llu,,,\n", _sample, _assertion, _release, _releaseDone);
    }
    if (fflush(_csv) != 0) {
        [self fail:[NSString stringWithFormat:@"Write CSV: %s", strerror(errno)]];
        return;
    }
    if (_sample == _samples) {
        printf("samples=%u successes=%u timeouts=%u\n", _sample, _sample - _timeouts, _timeouts);
        [self finish:_timeouts ? 1 : 0];
        return;
    }
    dispatch_after(after_ms(BETWEEN_RESETS_MS), dispatch_get_main_queue(), ^{
        [self beginReset];
    });
}

- (void)centralManager:(CBCentralManager *)central didDiscoverPeripheral:(CBPeripheral *)peripheral
     advertisementData:(NSDictionary<NSString *, id> *)data RSSI:(NSNumber *)rssi
{
    const uint64_t observed = now_ns();
    (void)central;
    // Match only data from the current report, never the cached peripheral.name.
    if (rssi.intValue == 127 || ![data[CBAdvertisementDataLocalNameKey] isEqualToString:_name] ||
        ![data[CBAdvertisementDataServiceUUIDsKey] containsObject:_service] ||
        ![data[CBAdvertisementDataIsConnectable] boolValue] ||
        (_peer && ![peripheral.identifier isEqual:_peer])) {
        return;
    }
    switch (_phase) {
    case AwaitingWarmup:
        _peer = peripheral.identifier;
        printf("scan_result=ok name=%s service=180D rssi_dbm=%d\n", _name.UTF8String, rssi.intValue);
        fflush(stdout);
        if (!_port) {
            [self finish:0];
            return;
        }
        [self beginReset];
        return;
    case HoldingReset:
        _lastDuringReset = observed;
        return;
    case AwaitingAdvertisement:
        [self recordAdvertisementAt:observed rssi:rssi.intValue];
        return;
    default:
        return;
    }
}
@end

static int print_usage(void)
{
    fputs("Usage: ble-timing status | authorize | scan-only ADV_NAME\n"
          "       ble-timing measure ADV_NAME /dev/cu.PORT NEW.csv [SAMPLES [TIMEOUT_MS]]\n", stderr);
    return 2;
}

int main(void)
{
    @autoreleasepool {
        NSArray<NSString *> *args = NSProcessInfo.processInfo.arguments;
        if (args.count < 2) {
            return print_usage();
        }
        NSString *mode = args[1];
        NSString *name = nil;
        NSString *port = nil;
        NSString *csv = nil;
        unsigned samples = DEFAULT_SAMPLES;
        unsigned timeout = DEFAULT_TIMEOUT_MS;
        if ([mode isEqualToString:@"status"] && args.count == 2) {
            printf("authorization=%ld\n", (long)CBManager.authorization);
            return CBManager.authorization == CBManagerAuthorizationAllowedAlways ? 0 : 1;
        }
        if ([mode isEqualToString:@"scan-only"] && args.count == 3 && args[2].length) {
            name = args[2];
        } else if ([mode isEqualToString:@"measure"] && args.count >= 5 && args.count <= 7 &&
                   args[2].length && [args[3] hasPrefix:@"/dev/cu."] && [args[4] isAbsolutePath]) {
            name = args[2];
            port = args[3];
            csv = args[4];
            if (args.count >= 6) {
                samples = positive_number(args[5], 200);
            }
            if (args.count == 7) {
                timeout = positive_number(args[6], 120000);
            }
            if (!samples || !timeout) {
                return print_usage();
            }
        } else if (![mode isEqualToString:@"authorize"] || args.count != 2) {
            return print_usage();
        }
        NSApplication *app = NSApplication.sharedApplication;
        __attribute__((objc_precise_lifetime)) Timing *timing = [[Timing alloc] initWithMode:mode
                                             name:name port:port csv:csv samples:samples timeout:timeout];
        [timing start];
        [app run];
    }
    return 1;
}
