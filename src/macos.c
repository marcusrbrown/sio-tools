#include "dragon.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static void match_number(CFMutableDictionaryRef match, CFStringRef key, int value) {
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberIntType, &value);
    CFDictionarySetValue(match, key, number);
    CFRelease(number);
}

static void on_input(void *context, IOReturn result, void *sender, IOHIDReportType type,
                     uint32_t id, uint8_t *data, CFIndex length) {
    (void)sender;
    if (result != kIOReturnSuccess) {
        fprintf(stderr, "Cannot read the Dragon adapter (0x%08x).\n", result);
    } else if (type == kIOHIDReportTypeInput && length == REPORT_SIZE &&
               id == data[0] && show_report(context, data)) {
        return;
    } else {
        fprintf(stderr, "Unexpected HID report: ID %u, %ld bytes.\n", id, length);
    }
    CFRunLoopStop(CFRunLoopGetCurrent());
}

static void on_removal(void *context, IOReturn result, void *sender) {
    (void)context;
    (void)result;
    (void)sender;
    fputs("Dragon adapter disconnected.\n", stderr);
    CFRunLoopStop(CFRunLoopGetCurrent());
}

static IOHIDDeviceRef open_dragon(void) {
    IOHIDManagerRef manager = IOHIDManagerCreate(NULL, kIOHIDOptionsTypeNone);
    CFMutableDictionaryRef match = CFDictionaryCreateMutable(
        NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    match_number(match, CFSTR(kIOHIDVendorIDKey), 0x0e8f);
    match_number(match, CFSTR(kIOHIDProductIDKey), 0x3013);
    match_number(match, CFSTR(kIOHIDDeviceUsagePageKey), kHIDPage_GenericDesktop);
    match_number(match, CFSTR(kIOHIDDeviceUsageKey), kHIDUsage_GD_Joystick);
    IOHIDManagerSetDeviceMatching(manager, match);
    CFRelease(match);

    CFSetRef devices = IOHIDManagerCopyDevices(manager);
    CFIndex count = devices ? CFSetGetCount(devices) : 0;
    IOHIDDeviceRef device = NULL;
    if (count == 1) {
        const void *item;
        CFSetGetValues(devices, &item);
        device = (IOHIDDeviceRef)CFRetain(item);
    } else {
        fprintf(stderr, "Found %ld Dragon adapters (0e8f:3013). Connect exactly one.\n", count);
    }
    if (devices) CFRelease(devices);
    CFRelease(manager);
    if (!device) return NULL;

    IOReturn result = IOHIDDeviceOpen(device, kIOHIDOptionsTypeNone);
    if (result != kIOReturnSuccess) {
        fprintf(stderr, "Cannot open the Dragon adapter (0x%08x).\n", result);
        CFRelease(device);
        return NULL;
    }
    return device;
}

static void close_dragon(IOHIDDeviceRef device) {
    IOHIDDeviceClose(device, kIOHIDOptionsTypeNone);
    CFRelease(device);
}

int read_usb(struct reader *reader) {
    IOHIDDeviceRef device = open_dragon();
    if (!device) return 1;

    uint8_t buffer[REPORT_SIZE];
    CFRunLoopRef loop = CFRunLoopGetCurrent();
    IOHIDDeviceRegisterInputReportCallback(device, buffer, sizeof buffer, on_input, reader);
    IOHIDDeviceRegisterRemovalCallback(device, on_removal, NULL);
    IOHIDDeviceScheduleWithRunLoop(device, loop, kCFRunLoopDefaultMode);
    fputs("Listening to Dragon 0e8f:3013. Press Ctrl-C to stop.\n", stderr);
    CFRunLoopRun();
    IOHIDDeviceUnscheduleFromRunLoop(device, loop, kCFRunLoopDefaultMode);
    close_dragon(device);
    return 1;
}

// Other adapters share this USB ID. Only write to the tested two-port layout.
static bool matches_dragon(IOHIDDeviceRef device) {
    uint8_t collection[] = {
        0x05, 0x01, 0x09, 0x04, 0xa1, 0x01, 0x85, 0x01, 0xa1, 0x02, 0x75, 0x08,
        0x95, 0x04, 0x15, 0x00, 0x26, 0xff, 0x00, 0x35, 0x00, 0x46, 0xff, 0x00,
        0x09, 0x32, 0x09, 0x35, 0x09, 0x30, 0x09, 0x31, 0x81, 0x02, 0x75, 0x04,
        0x95, 0x01, 0x25, 0x07, 0x46, 0x3b, 0x01, 0x65, 0x14, 0x09, 0x39, 0x81,
        0x42, 0x65, 0x00, 0x75, 0x01, 0x95, 0x10, 0x25, 0x01, 0x45, 0x01, 0x05,
        0x09, 0x19, 0x01, 0x29, 0x10, 0x81, 0x02, 0x06, 0x00, 0xff, 0x75, 0x01,
        0x95, 0x04, 0x25, 0x01, 0x45, 0x01, 0x09, 0x01, 0x81, 0x02, 0xc0, 0xa1,
        0x02, 0x75, 0x08, 0x95, 0x04, 0x46, 0xff, 0x00, 0x26, 0xff, 0x00, 0x09,
        0x02, 0x91, 0x02, 0xc0, 0xc0,
    };
    CFDataRef descriptor = IOHIDDeviceGetProperty(device, CFSTR(kIOHIDReportDescriptorKey));
    if (!descriptor || CFGetTypeID(descriptor) != CFDataGetTypeID() ||
        CFDataGetLength(descriptor) != 2 * sizeof collection) return false;

    const uint8_t *bytes = CFDataGetBytePtr(descriptor);
    if (memcmp(bytes, collection, sizeof collection)) return false;
    collection[7] = 2; // The second joystick differs only in its report ID.
    return memcmp(bytes + sizeof collection, collection, sizeof collection) == 0;
}

int rumble_usb(uint8_t port, bool pulse, bool dry_run) {
    const uint8_t on[] = {port, 0, 0, 0x7f, 0x7f};
    const uint8_t off[] = {port, 0, 0, 0, 0};
    if (dry_run) {
        if (pulse) print_hex(on, sizeof on);
        print_hex(off, sizeof off);
        return fflush(stdout) || ferror(stdout);
    }

    IOHIDDeviceRef device = open_dragon();
    if (!device) return 1;
    if (!matches_dragon(device)) {
        fputs("Unexpected HID descriptor. No output reports sent.\n", stderr);
        close_dragon(device);
        return 1;
    }

    // Defer termination and terminal suspension until after the stop attempt.
    sigset_t mask, previous;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGHUP);
    sigaddset(&mask, SIGQUIT);
    sigaddset(&mask, SIGTSTP);
    if (sigprocmask(SIG_BLOCK, &mask, &previous)) {
        perror("Cannot block signals");
        close_dragon(device);
        return 1;
    }
    IOReturn started = kIOReturnSuccess;
    if (pulse) {
        started = IOHIDDeviceSetReport(device, kIOHIDReportTypeOutput, port, on, sizeof on);
        if (!started) {
            struct timespec duration = {0, 300000000L};
            nanosleep(&duration, NULL);
        }
    }
    IOReturn stopped = IOHIDDeviceSetReport(device, kIOHIDReportTypeOutput, port, off, sizeof off);
    close_dragon(device);
    if (started) fprintf(stderr, "Rumble failed (0x%08x).\n", started);
    if (stopped) fprintf(stderr, "Stop failed (0x%08x). Unplug the adapter if vibration continues.\n", stopped);
    sigprocmask(SIG_SETMASK, &previous, NULL);
    return started || stopped;
}
