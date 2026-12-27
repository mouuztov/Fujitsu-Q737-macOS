#ifndef INTEL_ISH_HPP
#define INTEL_ISH_HPP

#include <IOKit/IOService.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/pci/IOPCIDevice.h>

// Intel Sunrise Point-LP ISH MMIO registers (Linux drivers/hid/intel-ish-hid/ipc/hw-ish-regs.h)
static constexpr uint32_t IPC_REG_PISR_CHV_AB    = 0x00;
static constexpr uint32_t IPC_REG_PIMR_CHV_AB    = 0x04;
static constexpr uint32_t IPC_REG_PIMR_BXT       = 0x08;
static constexpr uint32_t IPC_REG_PISR_BXT       = 0x0C;
static constexpr uint32_t IPC_REG_ISH_HOST_FWSTS = 0x34;
static constexpr uint32_t IPC_REG_HOST_COMM      = 0x38;
static constexpr uint32_t IPC_REG_ISH_RST_REG    = 0x44;
static constexpr uint32_t IPC_REG_HOST2ISH_DRBL  = 0x48;
static constexpr uint32_t IPC_REG_ISH2HOST_DRBL  = 0x54;
static constexpr uint32_t IPC_REG_ISH2HOST_MSG   = 0x60;  // 128 bytes
static constexpr uint32_t IPC_REG_HOST2ISH_MSG   = 0xE0;  // 128 bytes
static constexpr uint32_t IPC_REG_ISH_RMP2       = 0x368; // Remap 2 / DMA enable

static constexpr uint32_t IPC_RMP2_DMA_ENABLED   = 0x01U;
static constexpr uint32_t IPC_FWSTS_ILUP         = 0x01U;
static constexpr uint32_t IPC_FWSTS_ISHTP_READY  = 0x02U;
static constexpr uint32_t IPC_ILUP_UP_BIT        = (1U << 0);
static constexpr uint32_t IPC_HOST_READY_BIT     = (1U << 7);

static constexpr uint32_t IPC_DRBL_BUSY_BIT      = (1U << 31);
static constexpr uint32_t IPC_PROTOCOL_ISHTP     = 1U;
static constexpr uint32_t IPC_PROTOCOL_MNG       = 3U;

static constexpr uint32_t MNG_RX_CMPL_ENABLE     = 0U;
static constexpr uint32_t MNG_RX_CMPL_DISABLE    = 1U;
static constexpr uint32_t MNG_RX_CMPL_IND        = 2U;
static constexpr uint32_t MNG_RESET_NOTIFY       = 3U;
static constexpr uint32_t MNG_RESET_NOTIFY_ACK   = 4U;

// HBM commands & version (Linux drivers/hid/intel-ish-hid/ishtp/hbm.h)
static constexpr uint8_t HBM_MAJOR_VERSION       = 1;
static constexpr uint8_t HBM_MINOR_VERSION       = 0;

static constexpr uint8_t HBM_HOST_START_REQ      = 0x01;
static constexpr uint8_t HBM_HOST_START_RES      = 0x81;
static constexpr uint8_t HBM_HOST_ENUM_REQ       = 0x04;
static constexpr uint8_t HBM_HOST_ENUM_RES       = 0x84;
static constexpr uint8_t HBM_CLIENT_PROPS_REQ    = 0x05;
static constexpr uint8_t HBM_CLIENT_PROPS_RES    = 0x85;
static constexpr uint8_t HBM_CLIENT_CONNECT_REQ  = 0x06;
static constexpr uint8_t HBM_CLIENT_CONNECT_RES  = 0x86;
static constexpr uint8_t HBM_FLOW_CONTROL        = 0x08;

// ISHTP-HID hostif commands (Linux drivers/hid/intel-ish-hid/ishtp-hid.h)
static constexpr uint8_t HOSTIF_GET_HID_DESC       = 0;
static constexpr uint8_t HOSTIF_GET_REPORT_DESC    = 1;
static constexpr uint8_t HOSTIF_GET_FEATURE_REPORT = 2;
static constexpr uint8_t HOSTIF_SET_FEATURE_REPORT = 3;
static constexpr uint8_t HOSTIF_GET_INPUT_REPORT   = 4;
static constexpr uint8_t HOSTIF_PUBLISH_INPUT      = 5;
static constexpr uint8_t HOSTIF_PUBLISH_INPUT_LIST = 6;
static constexpr uint8_t HOSTIF_DM_ENUM_DEVICES    = 33; // 0x21 (HOSTIF_DM_COMMAND_BASE 32 + 1)
static constexpr uint8_t HOSTIF_IS_RESPONSE        = 0x80;

enum class IshState : uint32_t {
    Init = 0,
    WakeupWait,
    ResetSent,
    WaitFwReady,
    HbmStartSent,
    HbmEnumSent,
    HbmPropsQuery,
    HidConnectSent,
    HidWaitCredit,
    HidEnumSent,
    HidHidDescQuery,
    HidReportDescQuery,
    HidEnableAccel,
    Streaming,
    Failed
};

struct TxSlot {
    uint32_t drblHeader {0};
    uint32_t len {0};
    uint8_t  payload[128] {0};
};

struct AccelLayout {
    bool found {false};
    uint8_t devId {0};
    uint8_t reportId {0};
    uint16_t xBitOffset {0};
    uint16_t yBitOffset {0};
    uint16_t zBitOffset {0};
    uint8_t bitSize {16};
    bool isSigned {true};

    // Feature report properties to wake up sensor (Power State D0 + Reporting State All Events)
    uint8_t featReportId {0};
    uint16_t repStateBitOff {0};
    uint8_t repStateBitSize {0};
    int32_t repStateLogMin {1};
    uint16_t powerStateBitOff {0};
    uint8_t powerStateBitSize {0};
    int32_t powerStateLogMin {1};
    uint16_t intervalBitOff {0};
    uint8_t intervalBitSize {0};
};

class IntelISH : public IOService {
    OSDeclareDefaultStructors(IntelISH);

private:
    IOPCIDevice *pciDevice {nullptr};
    IOMemoryMap *bar0Map {nullptr};
    volatile uint8_t *mmioBase {nullptr};
    IOWorkLoop *workLoop {nullptr};
    IOTimerEventSource *pollTimer {nullptr};

    IshState state {IshState::Init};
    uint32_t tickCount {0};
    uint32_t stateTicks {0};
    uint32_t rxCount {0};
    uint32_t txCount {0};
    uint32_t txDropCount {0};
    uint32_t sampleCount {0};
    uint32_t hbmRetries {0};
    bool resetAcked {false};
    bool hbmStarted {false};

    // Lossless outbound IPC TX FIFO queue (waits for FW MNG_RX_CMPL_IND between packets)
    static constexpr uint32_t kTxQueueCap = 32;
    TxSlot txQueue[kTxQueueCap] {};
    uint32_t txHead {0};
    uint32_t txTail {0};
    uint32_t txUsed {0};
    bool txInFlight {false};
    uint32_t txInFlightTicks {0};

    uint32_t recentRxDrbl[8] {0};
    uint32_t recentRxIdx {0};
    uint32_t recentTxDrbl[8] {0};
    uint32_t recentTxIdx {0};

    void updateDrblHistory(const char *propName, const uint32_t *ring, uint32_t total, uint32_t idx);
    void updateRegDiagnostics();

    // HBM enumeration state
    uint8_t validAddrs[32] {0};
    int16_t nextPropAddr {-1};
    uint8_t hidFwAddr {0};
    uint32_t fwFlowCredits {0};
    static constexpr uint8_t kHostHidAddr = 1;

    // ISHTP reassembly buffer for HID client (8 KB for multi-sensor report descriptors)
    uint8_t hidReasmBuf[8192] {0};
    uint32_t hidReasmLen {0};

    // HID devices discovered via HOSTIF_DM_ENUM_DEVICES
    uint8_t hidDevIds[16] {0};
    uint32_t numHidDevs {0};
    uint32_t curDescIdx {0};

    // Parsed Accelerometer 3D layout & live readings
    AccelLayout accel {};
    int32_t accelX {0};
    int32_t accelY {0};
    int32_t accelZ {0};
    int32_t suggestedRot {0};
    uint32_t pollReqCounter {0};

    uint32_t regRead32(uint32_t off) const;
    void regWrite32(uint32_t off, uint32_t val);

    void ishSetHostReady();
    void ishWakeup();
    void clearTxQueue();
    bool enqueueIpc(uint32_t drblHeader, const void *payload, uint32_t len, bool urgent = false);
    bool flushTxQueue();
    bool sendIshtp(uint8_t fwAddr, uint8_t hostAddr, const void *data, uint32_t len);
    bool sendHbmStart();
    bool sendFlowControl(uint8_t fwAddr, uint8_t hostAddr);
    bool sendHostif(uint8_t cmd, uint8_t devId, const void *body, uint16_t bodyLen);

    void setState(IshState next, const char *name);
    void onTimer(IOTimerEventSource *sender);
    void drainIncoming();
    void handleMngMessage(uint32_t drbl, const uint8_t *buf, uint32_t len);
    void handleIshtpMessage(const uint8_t *buf, uint32_t len);
    void handleHbmMessage(const uint8_t *payload, uint32_t len);
    void handleHidMessage(const uint8_t *payload, uint32_t len);
    void queryNextClientProps();
    void parseHidReportDescriptor(uint8_t devId, const uint8_t *desc, uint32_t len);
    void parseAccelInputReport(const uint8_t *report, uint32_t len);
    void applyAccelFeatureAndStart(const uint8_t *featBuf, uint32_t len);
    void updateOrientation();

public:
    IOService *probe(IOService *provider, SInt32 *score) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
};

#endif // INTEL_ISH_HPP
