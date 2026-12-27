#ifndef FUJITSU_SMC_HPP
#define FUJITSU_SMC_HPP

#include <IOKit/IOService.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOInterruptEventSource.h>
#include <IOKit/acpi/IOACPIPlatformDevice.h>
#include <IOKit/hid/IOHIDDevice.h>

class FujitsuHIDDevice : public IOHIDDevice {
    OSDeclareDefaultStructors(FujitsuHIDDevice);

public:
    bool handleStart(IOService *provider) override;
    IOReturn newReportDescriptor(IOMemoryDescriptor **descriptor) const override;
    OSString *newTransportString() const override;
    OSString *newManufacturerString() const override;
    OSString *newProductString() const override;
    OSNumber *newVendorIDNumber() const override;
    OSNumber *newProductIDNumber() const override;

    void sendConsumerBit(uint8_t bitMask);
    void sendKeyboardUsage(uint8_t usageCode);
};

// ACPI _SB.FEXT (FUJ02E3) handler
class FujitsuSMC : public IOService {
    OSDeclareDefaultStructors(FujitsuSMC);

private:
    IOACPIPlatformDevice *fextDevice {nullptr};
    FujitsuHIDDevice *hidDevice {nullptr};
    uint32_t eventCount {0};
    uint16_t recentCodes[8] {0};
    uint32_t recentIdx {0};

    bool callFunc(uint32_t arg0, uint32_t arg1, uint32_t arg2, uint32_t arg3, uint32_t *outVal);
    void pollEvents();
    void dispatchButton(uint16_t scancode);
    void updateHistoryProperty();

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    IOReturn message(UInt32 type, IOService *provider, void *argument) override;
};

// ACPI _SB.PCI0.LPCB.BTNS (FUJ0421) hardware tablet button controller (I/O 0xFD70, IRQ 5)
class FujitsuButtons : public IOService {
    OSDeclareDefaultStructors(FujitsuButtons);

private:
    IOACPIPlatformDevice *btnsDevice {nullptr};
    IOWorkLoop *workLoop {nullptr};
    IOInterruptEventSource *interruptSource {nullptr};
    FujitsuHIDDevice *hidDevice {nullptr};
    uint16_t ioBase {0xFD70};
    uint32_t irqCount {0};
    uint32_t btnEventCount {0};
    uint16_t prevKeyMask {0};
    uint16_t recentMasks[8] {0};
    uint8_t recentPmdr[8] {0};
    uint32_t recentIdx {0};
    uint64_t lastTriggerNs {0};

    uint8_t readIndexedReg(uint8_t idx);
    uint16_t readKeyMask();
    void handleInterrupt(IOInterruptEventSource *sender, int count);
    void updateBtnHistoryProperty();

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
};

#endif // FUJITSU_SMC_HPP
