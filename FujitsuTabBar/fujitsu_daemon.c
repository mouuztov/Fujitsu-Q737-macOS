// fujitsu_daemon.c — Native macOS 12.0+ helper for Fujitsu ARROWS Tab Q737
// 1. Wacom Pen (056a:51ae, UsagePage 0x0D, Usage 0x02) side button remapper via IOHIDManager (0% CPU idle)
// 2. Zero-fork IntelISH accelerometer reader via direct IOKit (eliminates python3/ioreg beachballs)

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDManager.h>
#include <ApplicationServices/ApplicationServices.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>

static volatile sig_atomic_t gRunning = 1;
static int gLastBarrel1 = 0;
static int gLastBarrel2 = 0;
static int gPenEventCount = 0;
static int gPenMatched = 0;
static int gLastRotWritten = -999;
static uint64_t gLastSampleWritten = 0;

static void handleSignal(int sig) {
    (void)sig;
    gRunning = 0;
    CFRunLoopStop(CFRunLoopGetMain());
}

static void readActionPref(const char *key, const char *defVal, char *out, size_t outSz) {
    CFStringRef k = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
    CFStringRef app = CFSTR("com.fujitsu.tabbar");
    CFPropertyListRef v = CFPreferencesCopyAppValue(k, app);
    CFRelease(k);
    if (v && CFGetTypeID(v) == CFStringGetTypeID()) {
        if (!CFStringGetCString((CFStringRef)v, out, (CFIndex)outSz, kCFStringEncodingUTF8)) {
            snprintf(out, outSz, "%s", defVal);
        }
    } else {
        snprintf(out, outSz, "%s", defVal);
    }
    if (v) CFRelease(v);
}

static void postKey(CGKeyCode keyCode, CGEventFlags flags) {
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    CGEventRef down = CGEventCreateKeyboardEvent(src, keyCode, true);
    CGEventRef up = CGEventCreateKeyboardEvent(src, keyCode, false);
    if (down) {
        CGEventSetFlags(down, flags);
        CGEventPost(kCGHIDEventTap, down);
        CFRelease(down);
    }
    if (up) {
        CGEventSetFlags(up, flags);
        CGEventPost(kCGHIDEventTap, up);
        CFRelease(up);
    }
    if (src) CFRelease(src);
}

static void postRightClick(void) {
    CGEventRef cur = CGEventCreate(NULL);
    CGPoint pt = cur ? CGEventGetLocation(cur) : CGPointMake(0, 0);
    if (cur) CFRelease(cur);

    CGEventRef down = CGEventCreateMouseEvent(NULL, kCGEventRightMouseDown, pt, kCGMouseButtonRight);
    CGEventRef up = CGEventCreateMouseEvent(NULL, kCGEventRightMouseUp, pt, kCGMouseButtonRight);
    if (down) {
        CGEventPost(kCGHIDEventTap, down);
        CFRelease(down);
    }
    if (up) {
        CGEventPost(kCGHIDEventTap, up);
        CFRelease(up);
    }
}

static void triggerPenAction(const char *action) {
    if (!action || strcmp(action, "none") == 0) return;
    if (strcmp(action, "rightclick") == 0) {
        postRightClick();
    } else if (strcmp(action, "undo") == 0) {
        postKey(6, kCGEventFlagMaskCommand); // Cmd+Z
    } else if (strcmp(action, "keyboard") == 0) {
        postKey(79, 0); // F18 -> FujitsuTabBar toggles Virtual Keyboard
    } else if (strcmp(action, "escape") == 0) {
        postKey(53, 0); // Esc
    } else if (strcmp(action, "spotlight") == 0) {
        postKey(49, kCGEventFlagMaskCommand); // Cmd+Space
    } else if (strcmp(action, "screenshot") == 0) {
        postKey(23, kCGEventFlagMaskCommand | kCGEventFlagMaskShift); // Cmd+Shift+5
    }
}

static void writePenStatus(const char *note) {
    FILE *f = fopen("/tmp/fujitsu_pen_status", "w");
    if (!f) return;
    fprintf(f, "matched=%d events=%d b1=%d b2=%d note=%s\n",
            gPenMatched, gPenEventCount, gLastBarrel1, gLastBarrel2, note ? note : "ok");
    fclose(f);
}

static void hidDeviceMatched(void *ctx, IOReturn res, void *sender, IOHIDDeviceRef dev) {
    (void)ctx; (void)res; (void)sender; (void)dev;
    gPenMatched++;
    writePenStatus("matched");
}

static void hidDeviceRemoved(void *ctx, IOReturn res, void *sender, IOHIDDeviceRef dev) {
    (void)ctx; (void)res; (void)sender; (void)dev;
    if (gPenMatched > 0) gPenMatched--;
    writePenStatus("removed");
}

static void hidInputValueCallback(void *ctx, IOReturn res, void *sender, IOHIDValueRef value) {
    (void)ctx; (void)res; (void)sender;
    if (!value) return;
    IOHIDElementRef elem = IOHIDValueGetElement(value);
    if (!elem) return;

    uint32_t page = IOHIDElementGetUsagePage(elem);
    uint32_t usage = IOHIDElementGetUsage(elem);
    if (page != 0x0D) return; // Digitizer Usage Page

    CFIndex intVal = IOHIDValueGetIntegerValue(value);

    // Barrel Switch (Side Button 1, Usage 0x44 = 68)
    if (usage == 0x44) {
        int pressed = (intVal != 0) ? 1 : 0;
        if (pressed && !gLastBarrel1) {
            gPenEventCount++;
            char act[32];
            readActionPref("penBtn1Action", "rightclick", act, sizeof(act));
            triggerPenAction(act);
            writePenStatus("btn1");
        }
        gLastBarrel1 = pressed;
    }
    // Secondary Barrel Switch (Side Button 2, Usage 0x5A = 90)
    else if (usage == 0x5A) {
        int pressed = (intVal != 0) ? 1 : 0;
        if (pressed && !gLastBarrel2) {
            gPenEventCount++;
            char act[32];
            readActionPref("penBtn2Action", "undo", act, sizeof(act));
            triggerPenAction(act);
            writePenStatus("btn2");
        }
        gLastBarrel2 = pressed;
    }
}

static void readIshTimerCallback(CFRunLoopTimerRef timer, void *info) {
    (void)timer; (void)info;

    // Exit cleanly if parent FujitsuTabBar exited
    if (getppid() == 1) {
        gRunning = 0;
        CFRunLoopStop(CFRunLoopGetMain());
        return;
    }

    CFMutableDictionaryRef match = IOServiceMatching("IntelISH");
    if (!match) return;
    io_service_t svc = IOServiceGetMatchingService(kIOMainPortDefault, match);
    if (!svc) return;

    uint64_t samples = 0;
    int32_t rot = -1;
    char stateStr[32] = "NONE";

    CFTypeRef scRef = IORegistryEntryCreateCFProperty(svc, CFSTR("SampleCount"), kCFAllocatorDefault, 0);
    if (scRef && CFGetTypeID(scRef) == CFNumberGetTypeID()) {
        CFNumberGetValue((CFNumberRef)scRef, kCFNumberSInt64Type, &samples);
    }
    if (scRef) CFRelease(scRef);

    CFTypeRef srRef = IORegistryEntryCreateCFProperty(svc, CFSTR("SuggestedRotation"), kCFAllocatorDefault, 0);
    if (srRef && CFGetTypeID(srRef) == CFNumberGetTypeID()) {
        CFNumberGetValue((CFNumberRef)srRef, kCFNumberSInt32Type, &rot);
    }
    if (srRef) CFRelease(srRef);

    CFTypeRef stRef = IORegistryEntryCreateCFProperty(svc, CFSTR("ISHState"), kCFAllocatorDefault, 0);
    if (stRef && CFGetTypeID(stRef) == CFStringGetTypeID()) {
        CFStringGetCString((CFStringRef)stRef, stateStr, sizeof(stateStr), kCFStringEncodingUTF8);
    }
    if (stRef) CFRelease(stRef);

    IOObjectRelease(svc);

    // Apply optional user calibration from ~/.fujitsutabbar_rot ("invert" / "flip")
    const char *home = getenv("HOME");
    if (home && rot >= 0) {
        char calPath[512];
        snprintf(calPath, sizeof(calPath), "%s/.fujitsutabbar_rot", home);
        FILE *cf = fopen(calPath, "r");
        if (cf) {
            char buf[128] = {0};
            size_t n = fread(buf, 1, sizeof(buf) - 1, cf);
            buf[n] = '\0';
            fclose(cf);
            if (strstr(buf, "invert") && (rot == 90 || rot == 270)) {
                rot = 360 - rot;
            }
            if (strstr(buf, "flip") && (rot == 0 || rot == 180)) {
                rot = 180 - rot;
            }
        }
    }

    // Write /tmp/fujitsu_ish_rot only when rotation changes or first valid sample arrives
    if (rot != gLastRotWritten || (samples > 0 && gLastSampleWritten == 0)) {
        FILE *f = fopen("/tmp/fujitsu_ish_rot.tmp", "w");
        if (f) {
            fprintf(f, "%llu:%d:%s\n", (unsigned long long)samples, rot, stateStr);
            fclose(f);
            rename("/tmp/fujitsu_ish_rot.tmp", "/tmp/fujitsu_ish_rot");
            gLastRotWritten = rot;
            gLastSampleWritten = samples;
        }
    }
}

int main(void) {
    signal(SIGTERM, handleSignal);
    signal(SIGINT, handleSignal);

    // 1. Setup IOHIDManager for Wacom 056a:51ae Pen Interface (UsagePage=0x0D, Usage=0x02)
    IOHIDManagerRef mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (mgr) {
        CFMutableDictionaryRef match = CFDictionaryCreateMutable(
            kCFAllocatorDefault, 4,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
        );
        int vid = 0x056a;
        int pid = 0x51ae;
        int upage = 0x0D;
        int usage = 0x02;
        CFNumberRef nVid = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &vid);
        CFNumberRef nPid = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &pid);
        CFNumberRef nPage = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &upage);
        CFNumberRef nUsage = CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &usage);

        CFDictionarySetValue(match, CFSTR(kIOHIDVendorIDKey), nVid);
        CFDictionarySetValue(match, CFSTR(kIOHIDProductIDKey), nPid);
        CFDictionarySetValue(match, CFSTR(kIOHIDPrimaryUsagePageKey), nPage);
        CFDictionarySetValue(match, CFSTR(kIOHIDPrimaryUsageKey), nUsage);

        IOHIDManagerSetDeviceMatching(mgr, match);
        CFRelease(match);
        CFRelease(nVid); CFRelease(nPid); CFRelease(nPage); CFRelease(nUsage);

        IOHIDManagerRegisterDeviceMatchingCallback(mgr, hidDeviceMatched, NULL);
        IOHIDManagerRegisterDeviceRemovalCallback(mgr, hidDeviceRemoved, NULL);
        IOHIDManagerRegisterInputValueCallback(mgr, hidInputValueCallback, NULL);
        IOHIDManagerScheduleWithRunLoop(mgr, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);

        IOReturn rc = IOHIDManagerOpen(mgr, kIOHIDOptionsTypeNone);
        if (rc != kIOReturnSuccess) {
            char msg[64];
            snprintf(msg, sizeof(msg), "open_err_0x%x", (unsigned int)rc);
            writePenStatus(msg);
        } else {
            writePenStatus("opened");
        }
    }

    // 2. Direct zero-fork IntelISH timer (1.0s cadence, ~0.05ms per tick)
    readIshTimerCallback(NULL, NULL);
    CFRunLoopTimerRef ishTimer = CFRunLoopTimerCreate(
        kCFAllocatorDefault,
        CFAbsoluteTimeGetCurrent() + 1.0,
        1.0,
        0, 0,
        readIshTimerCallback,
        NULL
    );
    CFRunLoopAddTimer(CFRunLoopGetCurrent(), ishTimer, kCFRunLoopDefaultMode);

    while (gRunning) {
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.0, false);
    }

    CFRunLoopTimerInvalidate(ishTimer);
    CFRelease(ishTimer);
    if (mgr) {
        IOHIDManagerClose(mgr, kIOHIDOptionsTypeNone);
        CFRelease(mgr);
    }
    return 0;
}
