#include "dragon.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDUsageTables.h>
#include <stdio.h>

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

static void listen_device(IOHIDDeviceRef device, struct reader *reader) {
    IOReturn result = IOHIDDeviceOpen(device, kIOHIDOptionsTypeNone);
    if (result != kIOReturnSuccess) {
        fprintf(stderr, "Cannot open the Dragon adapter (0x%08x).\n", result);
        return;
    }

    uint8_t buffer[REPORT_SIZE];
    CFRunLoopRef loop = CFRunLoopGetCurrent();
    IOHIDDeviceRegisterInputReportCallback(device, buffer, sizeof buffer, on_input, reader);
    IOHIDDeviceRegisterRemovalCallback(device, on_removal, NULL);
    IOHIDDeviceScheduleWithRunLoop(device, loop, kCFRunLoopDefaultMode);
    fputs("Listening to Dragon 0e8f:3013. Press Ctrl-C to stop.\n", stderr);
    CFRunLoopRun();
    IOHIDDeviceUnscheduleFromRunLoop(device, loop, kCFRunLoopDefaultMode);
    IOHIDDeviceClose(device, kIOHIDOptionsTypeNone);
}

int read_usb(struct reader *reader) {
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
    if (count == 1) {
        const void *device;
        CFSetGetValues(devices, &device);
        listen_device((IOHIDDeviceRef)device, reader);
    } else {
        fprintf(stderr, "Found %ld Dragon adapters (0e8f:3013). Connect exactly one.\n", count);
    }
    if (devices) CFRelease(devices);
    CFRelease(manager);
    return 1;
}
