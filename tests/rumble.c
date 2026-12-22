#include "../src/dragon.h"

#include <IOKit/hid/IOHIDManager.h>
#include <assert.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Captured two-port Dragon report descriptor.
static uint8_t descriptor[] =
    "\x05\x01\x09\x04\xa1\x01\x85\x01\xa1\x02\x75\x08\x95\x04\x15\x00"
    "\x26\xff\x00\x35\x00\x46\xff\x00\x09\x32\x09\x35\x09\x30\x09\x31"
    "\x81\x02\x75\x04\x95\x01\x25\x07\x46\x3b\x01\x65\x14\x09\x39\x81"
    "\x42\x65\x00\x75\x01\x95\x10\x25\x01\x45\x01\x05\x09\x19\x01\x29"
    "\x10\x81\x02\x06\x00\xff\x75\x01\x95\x04\x25\x01\x45\x01\x09\x01"
    "\x81\x02\xc0\xa1\x02\x75\x08\x95\x04\x46\xff\x00\x26\xff\x00\x09"
    "\x02\x91\x02\xc0\xc0"
    "\x05\x01\x09\x04\xa1\x01\x85\x02\xa1\x02\x75\x08\x95\x04\x15\x00"
    "\x26\xff\x00\x35\x00\x46\xff\x00\x09\x32\x09\x35\x09\x30\x09\x31"
    "\x81\x02\x75\x04\x95\x01\x25\x07\x46\x3b\x01\x65\x14\x09\x39\x81"
    "\x42\x65\x00\x75\x01\x95\x10\x25\x01\x45\x01\x05\x09\x19\x01\x29"
    "\x10\x81\x02\x06\x00\xff\x75\x01\x95\x04\x25\x01\x45\x01\x09\x01"
    "\x81\x02\xc0\xa1\x02\x75\x08\x95\x04\x46\xff\x00\x26\xff\x00\x09"
    "\x02\x91\x02\xc0\xc0";

// One in-memory device. The test executable does not link IOKit.
IOHIDManagerRef IOHIDManagerCreate(CFAllocatorRef allocator, IOOptionBits options) {
    (void)options;
    return (IOHIDManagerRef)CFDataCreate(allocator, descriptor, sizeof descriptor - 1);
}

void IOHIDManagerSetDeviceMatching(IOHIDManagerRef manager, CFDictionaryRef matching) {
    (void)manager;
    (void)matching;
}

CFSetRef IOHIDManagerCopyDevices(IOHIDManagerRef manager) {
    const void *device = manager;
    return CFSetCreate(NULL, &device, 1, &kCFTypeSetCallBacks);
}

IOReturn IOHIDDeviceOpen(IOHIDDeviceRef device, IOOptionBits options) {
    (void)device;
    (void)options;
    return kIOReturnSuccess;
}

IOReturn IOHIDDeviceClose(IOHIDDeviceRef device, IOOptionBits options) {
    (void)device;
    (void)options;
    return kIOReturnSuccess;
}

CFTypeRef IOHIDDeviceGetProperty(IOHIDDeviceRef device, CFStringRef key) {
    assert(CFEqual(key, CFSTR(kIOHIDReportDescriptorKey)));
    return device;
}

void print_hex(const uint8_t *data, size_t length) {
    (void)data;
    (void)length;
    abort(); // Dry-run output is not a device write.
}

static uint8_t reports[2][5];
static int writes, fail_write, inject;
static int signal_at_stop;
static volatile sig_atomic_t delivered;

static void received(int signo) {
    delivered = signo;
}

IOReturn IOHIDDeviceSetReport(IOHIDDeviceRef device, IOHIDReportType type, CFIndex id,
                              const uint8_t *bytes, CFIndex length) {
    (void)device;
    assert(type == kIOHIDReportTypeOutput && length == 5 && id == bytes[0]);
    assert(writes < 2);
    memcpy(reports[writes++], bytes, 5);
    // Raise at the first write rather than racing the 300 ms sleep.
    if (writes == 1 && inject) assert(raise(inject) == 0);
    if (writes == 2) signal_at_stop = delivered;
    return writes == fail_write ? kIOReturnError : kIOReturnSuccess;
}

static void check_pulse(uint8_t port, int failed_write) {
    const uint8_t expected[][5] = {{port, 0, 0, 0x7f, 0x7f}, {port, 0, 0, 0, 0}};
    writes = 0;
    delivered = 0;
    fail_write = failed_write;
    int rc = rumble_usb(port, true, false);
    assert((rc != 0) == (failed_write != 0));
    assert(writes == 2 && !memcmp(reports, expected, sizeof expected));
}

int main(void) {
    const int signals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGTSTP};
    sigset_t unblocked;
    sigemptyset(&unblocked);
    for (size_t i = 0; i < sizeof signals / sizeof signals[0]; ++i) {
        assert(signal(signals[i], received) != SIG_ERR);
        sigaddset(&unblocked, signals[i]);
    }
    assert(sigprocmask(SIG_UNBLOCK, &unblocked, NULL) == 0);

    int failed = 0;
    for (size_t i = 0; i < sizeof signals / sizeof signals[0]; ++i) {
        inject = signals[i];
        check_pulse(2, 0);
        if (signal_at_stop || delivered != inject) {
            fprintf(stderr, "FAIL: signal %d not delivered after stop\n", inject);
            failed = 1;
        }
    }
    inject = 0;
    check_pulse(1, 1); // A failed start still needs a stop.
    check_pulse(1, 2); // A failed stop must reach the caller.

    const uint8_t stop[] = {2, 0, 0, 0, 0};
    writes = fail_write = 0;
    assert(rumble_usb(2, false, false) == 0);
    assert(writes == 1 && !memcmp(reports[0], stop, sizeof stop));

    writes = 0;
    descriptor[sizeof descriptor - 2] ^= 1; // Corrupt the last descriptor byte.
    assert(rumble_usb(2, true, false) != 0 && writes == 0);
    assert(rumble_usb(2, false, false) != 0 && writes == 0);
    return failed;
}
