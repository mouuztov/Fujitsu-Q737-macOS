#include "FujitsuSMC.hpp"
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <architecture/i386/pio.h>
#include <libkern/OSBase.h>

// Standard HID Report Descriptor:
// Report ID 1: Consumer Control (Vol+, Vol-, Mute, Bri+, Bri-)
// Report ID 2: Keyboard Function Keys (F13..F24)
static const uint8_t kFujitsuReportDescriptor[] = {
    // Report ID 1: Consumer Control
    0x05, 0x0C,        // Usage Page (Consumer)
    0x09, 0x01,        // Usage (Consumer Control)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x01,        //   Report ID (1)
    0x15, 0x00,        //   Logical Minimum (0)
    0x25, 0x01,        //   Logical Maximum (1)
    0x75, 0x01,        //   Report Size (1)
    0x95, 0x05,        //   Report Count (5)
    0x09, 0xE9,        //   Usage (Volume Increment)       - bit 0 (0x01)
    0x09, 0xEA,        //   Usage (Volume Decrement)       - bit 1 (0x02)
    0x09, 0xE2,        //   Usage (Mute)                   - bit 2 (0x04)
    0x09, 0x6F,        //   Usage (Display Brightness Inc) - bit 3 (0x08)
    0x09, 0x70,        //   Usage (Display Brightness Dec) - bit 4 (0x10)
    0x81, 0x02,        //   Input (Data,Var,Abs)
    0x75, 0x03,        //   Report Size (3)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x03,        //   Input (Const,Var,Abs)
    0xC0,              // End Collection

    // Report ID 2: Keyboard (1-key array for F13-F24 / shortcuts)
    0x05, 0x07,        // Usage Page (Keyboard/Keypad)
    0x09, 0x06,        // Usage (Keyboard)
    0xA1, 0x01,        // Collection (Application)
    0x85, 0x02,        //   Report ID (2)
    0x15, 0x00,        //   Logical Minimum (0)
    0x26, 0xFF, 0x00,  //   Logical Maximum (255)
    0x19, 0x00,        //   Usage Minimum (0)
    0x2A, 0xFF, 0x00,  //   Usage Maximum (255)
    0x75, 0x08,        //   Report Size (8)
    0x95, 0x01,        //   Report Count (1)
    0x81, 0x00,        //   Input (Data,Ary,Abs)
    0xC0               // End Collection
};

// ---------------- FujitsuHIDDevice ----------------

OSDefineMetaClassAndStructors(FujitsuHIDDevice, IOHIDDevice);

bool FujitsuHIDDevice::handleStart(IOService *provider) {
    if (!IOHIDDevice::handleStart(provider)) {
        return false;
    }
    setProperty("HIDDefaultBehavior", kOSBooleanTrue);
    return true;
}

IOReturn FujitsuHIDDevice::newReportDescriptor(IOMemoryDescriptor **descriptor) const {
    IOBufferMemoryDescriptor *buf = IOBufferMemoryDescriptor::withBytes(
        kFujitsuReportDescriptor,
        sizeof(kFujitsuReportDescriptor),
        kIODirectionNone
    );
    if (!buf) {
        return kIOReturnNoMemory;
    }
    *descriptor = buf;
    return kIOReturnSuccess;
}

OSString *FujitsuHIDDevice::newTransportString() const {
    return OSString::withCString("ACPI");
}

OSString *FujitsuHIDDevice::newManufacturerString() const {
    return OSString::withCString("Fujitsu");
}

OSString *FujitsuHIDDevice::newProductString() const {
    return OSString::withCString("Fujitsu Tablet Buttons");
}

OSNumber *FujitsuHIDDevice::newVendorIDNumber() const {
    return OSNumber::withNumber(0x10CFULL, 32);
}

OSNumber *FujitsuHIDDevice::newProductIDNumber() const {
    return OSNumber::withNumber(0x0421ULL, 32);
}

void FujitsuHIDDevice::sendConsumerBit(uint8_t bitMask) {
    uint8_t down[2] = { 0x01, bitMask };
    uint8_t up[2]   = { 0x01, 0x00 };

    IOMemoryDescriptor *d = IOBufferMemoryDescriptor::withBytes(down, sizeof(down), kIODirectionNone);
    if (d) {
        handleReport(d, kIOHIDReportTypeInput);
        d->release();
    }
    IOMemoryDescriptor *u = IOBufferMemoryDescriptor::withBytes(up, sizeof(up), kIODirectionNone);
    if (u) {
        handleReport(u, kIOHIDReportTypeInput);
        u->release();
    }
}

void FujitsuHIDDevice::sendKeyboardUsage(uint8_t usageCode) {
    uint8_t down[2] = { 0x02, usageCode };
    uint8_t up[2]   = { 0x02, 0x00 };

    IOMemoryDescriptor *d = IOBufferMemoryDescriptor::withBytes(down, sizeof(down), kIODirectionNone);
    if (d) {
        handleReport(d, kIOHIDReportTypeInput);
        d->release();
    }
    IOMemoryDescriptor *u = IOBufferMemoryDescriptor::withBytes(up, sizeof(up), kIODirectionNone);
    if (u) {
        handleReport(u, kIOHIDReportTypeInput);
        u->release();
    }
}

// ---------------- FujitsuSMC (FUJ02E3) ----------------

OSDefineMetaClassAndStructors(FujitsuSMC, IOService);

bool FujitsuSMC::callFunc(uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t *outVal) {
    if (!fextDevice) {
        return false;
    }
    OSObject *params[4];
    params[0] = OSNumber::withNumber(arg0, 32);
    params[1] = OSNumber::withNumber(arg1, 32);
    params[2] = OSNumber::withNumber(arg2, 32);
    params[3] = OSNumber::withNumber(arg3, 32);

    bool ok = (params[0] && params[1] && params[2] && params[3]);
    UInt32 result = 0;
    if (ok) {
        IOReturn ret = fextDevice->evaluateInteger("FUNC", &result, params, 4);
        ok = (ret == kIOReturnSuccess);
    }

    for (int i = 0; i < 4; i++) {
        if (params[i]) params[i]->release();
    }

    if (ok && outVal) {
        *outVal = result;
    }
    return ok;
}

IOService *FujitsuSMC::probe(IOService *provider, SInt32 *score) {
    IOService *res = IOService::probe(provider, score);
    if (!res) return nullptr;
    if (!OSDynamicCast(IOACPIPlatformDevice, provider)) {
        return nullptr;
    }
    return res;
}

bool FujitsuSMC::start(IOService *provider) {
    if (!IOService::start(provider)) {
        return false;
    }

    fextDevice = OSDynamicCast(IOACPIPlatformDevice, provider);
    if (!fextDevice) {
        return false;
    }
    fextDevice->retain();

    uint32_t caps = 0;
    if (callFunc(0x1000, 0, 0, 0, &caps)) {
        setProperty("FextCapabilities", caps, 32);
    }

    uint32_t btnCaps = 0;
    if (callFunc(0x1002, 0, 0, 0, &btnCaps)) {
        setProperty("ButtonCapabilities", btnCaps, 32);
    }

    for (int i = 0; i < 16; i++) {
        uint32_t val = 0;
        if (!callFunc(0x1002, 1, 0, 0, &val)) break;
        if (val == 0 || (val & 0x80000000U)) break;
    }

    setProperty("EventCount", 0ULL, 32);
    setProperty("LastButtonCode", 0ULL, 32);
    setProperty("LastFlags", 0ULL, 32);
    setProperty("ButtonHistory", "");

    hidDevice = new FujitsuHIDDevice;
    if (hidDevice && hidDevice->init(nullptr)) {
        if (hidDevice->attach(this)) {
            if (!hidDevice->start(this)) {
                hidDevice->detach(this);
                OSSafeReleaseNULL(hidDevice);
            }
        } else {
            OSSafeReleaseNULL(hidDevice);
        }
    } else {
        OSSafeReleaseNULL(hidDevice);
    }

    IOLog("FujitsuSMC: started on FUJ02E3 (caps=0x%x, btnCaps=0x%x, hid=%d)\n",
          caps, btnCaps, hidDevice ? 1 : 0);

    registerService();
    return true;
}

void FujitsuSMC::stop(IOService *provider) {
    if (hidDevice) {
        hidDevice->stop(this);
        hidDevice->detach(this);
        OSSafeReleaseNULL(hidDevice);
    }
    OSSafeReleaseNULL(fextDevice);
    IOService::stop(provider);
}

void FujitsuSMC::updateHistoryProperty() {
    char buf[96];
    size_t pos = 0;
    buf[0] = '\0';
    uint32_t count = eventCount < 8 ? eventCount : 8;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t idx = (recentIdx + 8 - count + i) % 8;
        int n = snprintf(buf + pos, sizeof(buf) - pos, "%s0x%03X", i ? "," : "", recentCodes[idx]);
        if (n <= 0 || pos + static_cast<size_t>(n) >= sizeof(buf)) break;
        pos += static_cast<size_t>(n);
    }
    setProperty("ButtonHistory", buf);
}

void FujitsuSMC::dispatchButton(uint16_t scancode) {
    if (!hidDevice) return;
    switch (scancode) {
        case 0x410: hidDevice->sendKeyboardUsage(0x6D); break; // F18
        case 0x411: hidDevice->sendKeyboardUsage(0x6E); break; // F19
        case 0x412: hidDevice->sendKeyboardUsage(0x6F); break; // F20
        case 0x413: hidDevice->sendKeyboardUsage(0x6C); break; // F17
        default:
            if (scancode >= 0x400 && scancode <= 0x4FF) {
                hidDevice->sendKeyboardUsage(0x6D);
            }
            break;
    }
}

void FujitsuSMC::pollEvents() {
    uint32_t flags = 0;
    if (callFunc(0x1000, 1, 0, 0, &flags)) {
        setProperty("LastFlags", flags, 32);
    }

    for (int i = 0; i < 16; i++) {
        uint32_t raw = 0;
        if (!callFunc(0x1002, 1, 0, 0, &raw)) break;
        if (raw == 0 || (raw & 0x80000000U)) break;

        uint16_t code = static_cast<uint16_t>(raw & 0x0FFFU);
        if (code == 0) continue;

        eventCount++;
        recentCodes[recentIdx] = code;
        recentIdx = (recentIdx + 1) % 8;

        setProperty("EventCount", eventCount, 32);
        setProperty("LastButtonCode", code, 32);
        updateHistoryProperty();

        IOLog("FujitsuSMC: FEXT event raw=0x%08x code=0x%03x\n", raw, code);
        dispatchButton(code);
    }
}

IOReturn FujitsuSMC::message(UInt32 type, IOService *provider, void *argument) {
    if (type == kIOACPIMessageDeviceNotification) {
        pollEvents();
        return kIOReturnSuccess;
    }
    return IOService::message(type, provider, argument);
}

// ---------------- FujitsuButtons (FUJ0421 @ I/O 0xFD70, IRQ 5) ----------------

OSDefineMetaClassAndStructors(FujitsuButtons, IOService);

IOService *FujitsuButtons::probe(IOService *provider, SInt32 *score) {
    IOService *res = IOService::probe(provider, score);
    if (!res) return nullptr;
    if (!OSDynamicCast(IOACPIPlatformDevice, provider)) {
        return nullptr;
    }
    return res;
}

uint8_t FujitsuButtons::readIndexedReg(uint8_t idx) {
    uint8_t saved = inb(ioBase);
    outb(ioBase, idx);
    uint8_t val = inb(static_cast<uint16_t>(ioBase + 4));
    outb(ioBase, saved);
    return val;
}

uint16_t FujitsuButtons::readKeyMask() {
    uint8_t lo = readIndexedReg(0xDE);
    uint8_t hi = readIndexedReg(0xDF);
    return static_cast<uint16_t>((static_cast<uint16_t>(lo) | (static_cast<uint16_t>(hi) << 8)) ^ 0xFFFFU);
}

bool FujitsuButtons::start(IOService *provider) {
    if (!IOService::start(provider)) {
        return false;
    }

    btnsDevice = OSDynamicCast(IOACPIPlatformDevice, provider);
    if (!btnsDevice) {
        return false;
    }
    btnsDevice->retain();

    IODeviceMemory *mem = btnsDevice->getDeviceMemoryWithIndex(0);
    if (mem) {
        IOPhysicalAddress addr = mem->getPhysicalAddress();
        if (addr > 0 && addr <= 0xFFFF) {
            ioBase = static_cast<uint16_t>(addr);
        }
    }

    uint8_t initStatus = inb(static_cast<uint16_t>(ioBase + 6));
    uint8_t initId = inb(ioBase);
    for (int i = 0; i < 16; i++) {
        uint8_t st = inb(static_cast<uint16_t>(ioBase + 6));
        if ((st & 0x01) == 0) break;
        (void)inb(static_cast<uint16_t>(ioBase + 2));
    }
    prevKeyMask = readKeyMask();

    setProperty("IOBase", ioBase, 32);
    setProperty("InitialPMID", initId, 32);
    setProperty("InitialPMCR", initStatus, 32);
    setProperty("InitialKeyMask", prevKeyMask, 32);
    setProperty("IRQCount", 0ULL, 32);
    setProperty("BtnEventCount", 0ULL, 32);
    setProperty("LastKeyMask", prevKeyMask, 32);
    setProperty("LastBtnByte", 0ULL, 32);
    setProperty("BtnHistory", "");

    // Attach virtual HID device
    hidDevice = new FujitsuHIDDevice;
    if (hidDevice && hidDevice->init(nullptr)) {
        if (hidDevice->attach(this)) {
            if (!hidDevice->start(this)) {
                hidDevice->detach(this);
                OSSafeReleaseNULL(hidDevice);
            }
        } else {
            OSSafeReleaseNULL(hidDevice);
        }
    } else {
        OSSafeReleaseNULL(hidDevice);
    }

    // Attach IRQ 5 interrupt source on dedicated workloop
    workLoop = IOWorkLoop::workLoop();
    if (workLoop) {
        interruptSource = IOInterruptEventSource::interruptEventSource(
            this,
            OSMemberFunctionCast(IOInterruptEventAction, this, &FujitsuButtons::handleInterrupt),
            btnsDevice,
            0
        );
        if (interruptSource) {
            if (workLoop->addEventSource(interruptSource) == kIOReturnSuccess) {
                interruptSource->enable();
                setProperty("IRQEnabled", kOSBooleanTrue);
            } else {
                OSSafeReleaseNULL(interruptSource);
                setProperty("IRQEnabled", kOSBooleanFalse);
            }
        }
    }

    IOLog("FujitsuButtons: started on FUJ0421 (ioBase=0x%04x, pmid=0x%02x, pmcr=0x%02x, irq=%d)\n",
          ioBase, initId, initStatus, interruptSource ? 1 : 0);

    registerService();
    return true;
}

void FujitsuButtons::stop(IOService *provider) {
    if (interruptSource) {
        interruptSource->disable();
        if (workLoop) {
            workLoop->removeEventSource(interruptSource);
        }
        OSSafeReleaseNULL(interruptSource);
    }
    OSSafeReleaseNULL(workLoop);
    if (hidDevice) {
        hidDevice->stop(this);
        hidDevice->detach(this);
        OSSafeReleaseNULL(hidDevice);
    }
    OSSafeReleaseNULL(btnsDevice);
    IOService::stop(provider);
}

void FujitsuButtons::updateBtnHistoryProperty() {
    char buf[160];
    size_t pos = 0;
    buf[0] = '\0';
    uint32_t count = btnEventCount < 8 ? btnEventCount : 8;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t idx = (recentIdx + 8 - count + i) % 8;
        int n = snprintf(buf + pos, sizeof(buf) - pos, "%s%02X:%04X",
                         i ? "," : "", recentPmdr[idx], recentMasks[idx]);
        if (n <= 0 || pos + static_cast<size_t>(n) >= sizeof(buf)) break;
        pos += static_cast<size_t>(n);
    }
    setProperty("BtnHistory", buf);
}

void FujitsuButtons::handleInterrupt(IOInterruptEventSource *sender, int count) {
    (void)sender;
    (void)count;

    irqCount++;
    setProperty("IRQCount", irqCount, 32);

    for (int i = 0; i < 16; i++) {
        uint8_t st = inb(static_cast<uint16_t>(ioBase + 6));
        if ((st & 0x01) == 0) break;

        uint8_t val = inb(static_cast<uint16_t>(ioBase + 2));
        uint16_t keymask = readKeyMask();
        uint16_t pressed = static_cast<uint16_t>(keymask & ~prevKeyMask);

        btnEventCount++;
        recentPmdr[recentIdx] = val;
        recentMasks[recentIdx] = keymask;
        recentIdx = (recentIdx + 1) % 8;

        setProperty("BtnEventCount", btnEventCount, 32);
        setProperty("LastBtnByte", val, 32);
        setProperty("LastKeyMask", keymask, 32);
        updateBtnHistoryProperty();

        IOLog("FujitsuButtons: IRQ#%u st=0x%02x pmdr=0x%02x mask=0x%04x pressed=0x%04x\n",
              irqCount, st, val, keymask, pressed);

        bool shouldTrigger = false;
        if (pressed != 0) {
            // Standard FUJ0421 IndexField 0xDE/0xDF rising-edge button press
            shouldTrigger = true;
        } else if (keymask == 0 && prevKeyMask == 0 && val == 0) {
            // Fallback for single-button models that only pulse IRQ5 (odd=press, even=release)
            if ((btnEventCount & 1U) == 1U) {
                shouldTrigger = true;
            }
        }
        prevKeyMask = keymask;

        if (shouldTrigger && hidDevice) {
            uint64_t nowAbs = 0, nowNs = 0;
            clock_get_uptime(&nowAbs);
            absolutetime_to_nanoseconds(nowAbs, &nowNs);
            if (nowNs - lastTriggerNs >= 250000000ULL) {
                lastTriggerNs = nowNs;
                hidDevice->sendKeyboardUsage(0x6D); // HID F18 (macOS keyCode 79)
            }
        }
    }
}
