#include "IntelISH.hpp"
#include <IOKit/IOLib.h>
#include <libkern/OSBase.h>

// Intel ISHTP HID Client GUID: {33AECD58-B679-4E54-9BD9-A04D34F0C226}
static const uint8_t kHidClientUuid[16] = {
    0x58, 0xCD, 0xAE, 0x33, 0x79, 0xB6, 0x54, 0x4E,
    0x9B, 0xD9, 0xA0, 0x4D, 0x34, 0xF0, 0xC2, 0x26
};

struct __attribute__((packed)) IshtpMsgHdr {
    uint32_t fwAddr      : 8;
    uint32_t hostAddr    : 8;
    uint32_t length      : 9;
    uint32_t reserved    : 6;
    uint32_t msgComplete : 1;
};

struct __attribute__((packed)) HostifMsgHdr {
    uint8_t  command;
    uint8_t  deviceId;
    uint8_t  status;
    uint8_t  flags;
    uint16_t size;
};

// Linux drivers/hid/intel-ish-hid/ishtp-hid.h: struct device_info (9 bytes packed)
struct __attribute__((packed)) IshDeviceInfo {
    uint32_t devId;
    uint8_t  devClass;
    uint16_t pid;
    uint16_t vid;
};

OSDefineMetaClassAndStructors(IntelISH, IOService);

static inline uint32_t buildIpcHeader(uint32_t len, uint32_t proto, uint32_t busy) {
    return ((busy & 1U) << 31) | ((proto & 0x0FU) << 10) | (len & 0x3FFU);
}

static inline uint32_t buildMngHeader(uint32_t cmd, uint32_t len) {
    return IPC_DRBL_BUSY_BIT | ((cmd & 0x0FU) << 16) | (IPC_PROTOCOL_MNG << 10) | (len & 0x3FFU);
}

static void formatHex(char *out, size_t outSz, const uint8_t *data, uint32_t len, uint32_t maxBytes) {
    size_t pos = 0;
    out[0] = '\0';
    uint32_t show = len < maxBytes ? len : maxBytes;
    for (uint32_t i = 0; i < show; i++) {
        int n = snprintf(out + pos, outSz - pos, "%02X", data[i]);
        if (n <= 0 || pos + static_cast<size_t>(n) >= outSz) break;
        pos += static_cast<size_t>(n);
    }
}

void IntelISH::updateDrblHistory(const char *propName, const uint32_t *ring, uint32_t total, uint32_t idx) {
    char buf[96];
    size_t pos = 0;
    buf[0] = '\0';
    uint32_t cnt = total < 8 ? total : 8;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t r = (idx + 8 - cnt + i) % 8;
        int n = snprintf(buf + pos, sizeof(buf) - pos, "%s%08X", i ? "," : "", ring[r]);
        if (n <= 0 || pos + static_cast<size_t>(n) >= sizeof(buf)) break;
        pos += static_cast<size_t>(n);
    }
    setProperty(propName, buf);
}

void IntelISH::updateRegDiagnostics() {
    if (!mmioBase) return;
    setProperty("FWStatus", regRead32(IPC_REG_ISH_HOST_FWSTS), 32);
    setProperty("HostComm", regRead32(IPC_REG_HOST_COMM), 32);
    setProperty("RMP2", regRead32(IPC_REG_ISH_RMP2), 32);
    setProperty("PISR", regRead32(IPC_REG_PISR_BXT), 32);
    setProperty("TXQueued", txUsed, 32);
    setProperty("TXDrops", txDropCount, 32);
    setProperty("FwFlowCredits", fwFlowCredits, 32);
}

uint32_t IntelISH::regRead32(uint32_t off) const {
    if (!mmioBase || off > 0xFFC) return 0xFFFFFFFFU;
    return *reinterpret_cast<volatile uint32_t *>(mmioBase + off);
}

void IntelISH::regWrite32(uint32_t off, uint32_t val) {
    if (!mmioBase || off > 0xFFC) return;
    *reinterpret_cast<volatile uint32_t *>(mmioBase + off) = val;
}

void IntelISH::ishSetHostReady() {
    uint32_t hcomm = regRead32(IPC_REG_HOST_COMM);
    regWrite32(IPC_REG_HOST_COMM, hcomm | IPC_ILUP_UP_BIT | IPC_HOST_READY_BIT);
    (void)regRead32(IPC_REG_ISH_HOST_FWSTS);
}

void IntelISH::clearTxQueue() {
    txHead = 0;
    txTail = 0;
    txUsed = 0;
    txInFlight = false;
    txInFlightTicks = 0;
}

void IntelISH::ishWakeup() {
    // Exact Linux drivers/hid/intel-ish-hid/ipc/ipc.c ish_wakeup() sequence
    clearTxQueue();
    regWrite32(IPC_REG_ISH_RMP2, IPC_RMP2_DMA_ENABLED);
    regWrite32(IPC_REG_HOST2ISH_DRBL, IPC_DRBL_BUSY_BIT);
    (void)regRead32(IPC_REG_ISH_HOST_FWSTS);

    txInFlight = true;
    txInFlightTicks = 0;
    txCount++;
    recentTxDrbl[recentTxIdx] = IPC_DRBL_BUSY_BIT;
    recentTxIdx = (recentTxIdx + 1) % 8;
    setProperty("TXCount", txCount, 32);
    updateDrblHistory("TXHistory", recentTxDrbl, txCount, recentTxIdx);
    updateRegDiagnostics();
}

void IntelISH::setState(IshState next, const char *name) {
    state = next;
    stateTicks = 0;
    setProperty("ISHState", name);
}

bool IntelISH::enqueueIpc(uint32_t drblHeader, const void *payload, uint32_t len, bool urgent) {
    if (!mmioBase || len > 128) return false;
    if (txUsed >= kTxQueueCap) {
        txDropCount++;
        setProperty("TXDrops", txDropCount, 32);
        return false;
    }

    uint32_t slotIdx = 0;
    if (urgent) {
        txHead = (txHead + kTxQueueCap - 1U) % kTxQueueCap;
        slotIdx = txHead;
    } else {
        slotIdx = txTail;
        txTail = (txTail + 1U) % kTxQueueCap;
    }
    txUsed++;

    TxSlot &s = txQueue[slotIdx];
    s.drblHeader = drblHeader;
    s.len = len;
    bzero(s.payload, sizeof(s.payload));
    if (payload && len > 0) {
        memcpy(s.payload, payload, len);
    }
    return true;
}

bool IntelISH::flushTxQueue() {
    if (!mmioBase || txUsed == 0) return false;
    if (txInFlight) return false;
    if (regRead32(IPC_REG_HOST2ISH_DRBL) & IPC_DRBL_BUSY_BIT) return false;

    TxSlot &s = txQueue[txHead];
    if (s.len > 0) {
        uint32_t dwords = (s.len + 3U) / 4U;
        for (uint32_t i = 0; i < dwords; i++) {
            uint32_t w = 0;
            memcpy(&w, s.payload + i * 4U, 4);
            regWrite32(IPC_REG_HOST2ISH_MSG + i * 4U, w);
        }
    }

    uint32_t drbl = s.drblHeader;
    txHead = (txHead + 1U) % kTxQueueCap;
    txUsed--;

    regWrite32(IPC_REG_HOST2ISH_DRBL, drbl);
    (void)regRead32(IPC_REG_ISH_HOST_FWSTS);

    txInFlight = true;
    txInFlightTicks = 0;
    txCount++;
    recentTxDrbl[recentTxIdx] = drbl;
    recentTxIdx = (recentTxIdx + 1) % 8;
    setProperty("TXCount", txCount, 32);
    updateDrblHistory("TXHistory", recentTxDrbl, txCount, recentTxIdx);
    return true;
}

bool IntelISH::sendIshtp(uint8_t fwAddr, uint8_t hostAddr, const void *data, uint32_t len) {
    if (len > 120) return false;
    uint8_t pkt[128];
    bzero(pkt, sizeof(pkt));
    IshtpMsgHdr hdr {};
    hdr.fwAddr = fwAddr;
    hdr.hostAddr = hostAddr;
    hdr.length = len;
    hdr.reserved = 0;
    hdr.msgComplete = 1;
    memcpy(pkt, &hdr, sizeof(hdr));
    if (data && len > 0) {
        memcpy(pkt + sizeof(hdr), data, len);
    }
    uint32_t total = static_cast<uint32_t>(sizeof(hdr)) + len;
    return enqueueIpc(buildIpcHeader(total, IPC_PROTOCOL_ISHTP, 1), pkt, total, false);
}

bool IntelISH::sendHbmStart() {
    // Linux hbm.h: struct hbm_host_version_request { u8 cmd; u8 reserved; u8 minor; u8 major; }
    uint8_t req[4] = { HBM_HOST_START_REQ, 0x00, HBM_MINOR_VERSION, HBM_MAJOR_VERSION };
    return sendIshtp(0, 0, req, sizeof(req));
}

bool IntelISH::sendFlowControl(uint8_t fwAddr, uint8_t hostAddr) {
    uint8_t fc[8] = { HBM_FLOW_CONTROL, fwAddr, hostAddr, 0, 0, 0, 0, 0 };
    return sendIshtp(0, 0, fc, sizeof(fc));
}

bool IntelISH::sendHostif(uint8_t cmd, uint8_t devId, const void *body, uint16_t bodyLen) {
    if (hidFwAddr == 0 || sizeof(HostifMsgHdr) + bodyLen > 120) return false;
    uint8_t buf[120];
    HostifMsgHdr h {};
    h.command = cmd;
    h.deviceId = devId;
    h.status = 0;
    h.flags = 0;
    h.size = bodyLen;
    memcpy(buf, &h, sizeof(h));
    if (body && bodyLen > 0) {
        memcpy(buf + sizeof(h), body, bodyLen);
    }
    if (fwFlowCredits > 0) {
        fwFlowCredits--;
        setProperty("FwFlowCredits", fwFlowCredits, 32);
    }
    return sendIshtp(hidFwAddr, kHostHidAddr, buf, static_cast<uint32_t>(sizeof(h)) + bodyLen);
}

IOService *IntelISH::probe(IOService *provider, SInt32 *score) {
    IOService *res = IOService::probe(provider, score);
    if (!res) return nullptr;
    IOPCIDevice *pci = OSDynamicCast(IOPCIDevice, provider);
    if (!pci) return nullptr;
    return res;
}

bool IntelISH::start(IOService *provider) {
    if (!IOService::start(provider)) {
        return false;
    }

    pciDevice = OSDynamicCast(IOPCIDevice, provider);
    if (!pciDevice) {
        return false;
    }
    pciDevice->retain();

    pciDevice->setMemoryEnable(true);
    pciDevice->setBusMasterEnable(true);

    bar0Map = pciDevice->mapDeviceMemoryWithIndex(0);
    if (!bar0Map) {
        setState(IshState::Failed, "FAILED_NO_BAR0");
        IOLog("IntelISH: failed to map BAR0\n");
        registerService();
        return true;
    }

    mmioBase = reinterpret_cast<volatile uint8_t *>(bar0Map->getVirtualAddress());
    uint32_t fwsts = regRead32(IPC_REG_ISH_HOST_FWSTS);
    uint32_t hcomm = regRead32(IPC_REG_HOST_COMM);

    setProperty("DriverVersion", "1.4.0");
    setProperty("FWStatusInit", fwsts, 32);
    setProperty("RXCount", 0ULL, 32);
    setProperty("TXCount", 0ULL, 32);
    setProperty("TXDrops", 0ULL, 32);
    setProperty("SampleCount", 0ULL, 32);
    setProperty("AccelX", 0ULL, 32);
    setProperty("AccelY", 0ULL, 32);
    setProperty("AccelZ", 0ULL, 32);
    setProperty("SuggestedRotation", 0ULL, 32);
    setProperty("HIDFwAddr", 0ULL, 32);
    setProperty("NumHIDDevices", 0ULL, 32);
    setProperty("FwFlowCredits", 0ULL, 32);
    setProperty("AccelFound", kOSBooleanFalse);
    setProperty("ResetAcked", kOSBooleanFalse);
    setProperty("HbmStarted", kOSBooleanFalse);

    // Mask PCI interrupts cleanly since we operate in safe polling mode
    regWrite32(IPC_REG_PIMR_BXT, 0);
    ishSetHostReady();
    updateRegDiagnostics();

    workLoop = IOWorkLoop::workLoop();
    if (workLoop) {
        pollTimer = IOTimerEventSource::timerEventSource(
            this,
            OSMemberFunctionCast(IOTimerEventSource::Action, this, &IntelISH::onTimer)
        );
        if (pollTimer && workLoop->addEventSource(pollTimer) == kIOReturnSuccess) {
            setState(IshState::Init, "INIT");
            pollTimer->setTimeoutMS(150);
        }
    }

    IOLog("IntelISH v1.4.0: started on 8086:9d35 (FWSTS=0x%08x, HCOMM=0x%08x)\n", fwsts, hcomm);
    registerService();
    return true;
}

void IntelISH::stop(IOService *provider) {
    if (pollTimer) {
        pollTimer->cancelTimeout();
        if (workLoop) workLoop->removeEventSource(pollTimer);
        OSSafeReleaseNULL(pollTimer);
    }
    OSSafeReleaseNULL(workLoop);
    mmioBase = nullptr;
    OSSafeReleaseNULL(bar0Map);
    OSSafeReleaseNULL(pciDevice);
    IOService::stop(provider);
}

void IntelISH::drainIncoming() {
    for (int iter = 0; iter < 32; iter++) {
        uint32_t drbl = regRead32(IPC_REG_ISH2HOST_DRBL);
        if ((drbl & IPC_DRBL_BUSY_BIT) == 0) break;

        uint32_t proto = (drbl >> 10) & 0x0FU;
        uint32_t len = drbl & 0x3FFU;
        if (len > 128) len = 128;

        uint8_t buf[128];
        bzero(buf, sizeof(buf));
        uint32_t readLen = (len > 0) ? len : 4U;
        uint32_t dwords = (readLen + 3U) / 4U;
        for (uint32_t i = 0; i < dwords; i++) {
            uint32_t w = regRead32(IPC_REG_ISH2HOST_MSG + i * 4U);
            memcpy(buf + i * 4U, &w, 4);
        }

        // Clear inbound doorbell busy bit to acknowledge receipt
        regWrite32(IPC_REG_ISH2HOST_DRBL, 0);
        (void)regRead32(IPC_REG_ISH_HOST_FWSTS);

        rxCount++;
        recentRxDrbl[recentRxIdx] = drbl;
        recentRxIdx = (recentRxIdx + 1) % 8;
        setProperty("RXCount", rxCount, 32);
        setProperty("LastRXDrbl", drbl, 32);
        updateDrblHistory("RXHistory", recentRxDrbl, rxCount, recentRxIdx);

        if (len > 0) {
            char hexbuf[72];
            formatHex(hexbuf, sizeof(hexbuf), buf, len, 24);
            setProperty("LastPayloadHex", hexbuf);
        }

        if (proto == IPC_PROTOCOL_MNG) {
            handleMngMessage(drbl, buf, len);
        } else if (proto == IPC_PROTOCOL_ISHTP) {
            // Queue RX completion ack at front of TX FIFO before handling payload
            enqueueIpc(buildMngHeader(MNG_RX_CMPL_IND, 0), nullptr, 0, true);
            handleIshtpMessage(buf, len);
        }

        // Try pumping TX FIFO right away if previous TX already completed
        flushTxQueue();
    }
}

void IntelISH::handleMngMessage(uint32_t drbl, const uint8_t *buf, uint32_t len) {
    uint32_t cmd = (drbl >> 16) & 0x0FU;
    if (cmd == MNG_RX_CMPL_IND) {
        // FW finished reading our previous HOST2ISH message -> release TX pipeline!
        txInFlight = false;
        txInFlightTicks = 0;
        flushTxQueue();
    } else if (cmd == MNG_RESET_NOTIFY) {
        uint32_t resetId = 0;
        if (len >= 4) {
            memcpy(&resetId, buf, 4);
            resetId &= 0xFFFFU;
        } else if (len >= 2) {
            uint16_t r16 = 0;
            memcpy(&r16, buf, 2);
            resetId = r16;
        } else {
            uint32_t r32 = 0;
            memcpy(&r32, buf, 4);
            resetId = r32 & 0xFFFFU;
        }

        clearTxQueue();
        ishSetHostReady();
        enqueueIpc(buildMngHeader(MNG_RESET_NOTIFY_ACK, sizeof(uint32_t)), &resetId, sizeof(uint32_t), true);
        flushTxQueue();

        resetAcked = true;
        setProperty("ResetAcked", kOSBooleanTrue);
        setProperty("LastResetId", resetId, 32);

        hidReasmLen = 0;
        hidFwAddr = 0;
        fwFlowCredits = 0;
        hbmStarted = false;
        hbmRetries = 0;
        setState(IshState::WaitFwReady, "WAIT_FW_READY");
    } else if (cmd == MNG_RESET_NOTIFY_ACK) {
        resetAcked = true;
        setProperty("ResetAcked", kOSBooleanTrue);
        if (state == IshState::ResetSent || state == IshState::WakeupWait || state == IshState::Init) {
            setState(IshState::WaitFwReady, "WAIT_FW_READY");
        }
    }
}

void IntelISH::handleIshtpMessage(const uint8_t *buf, uint32_t len) {
    if (len < sizeof(IshtpMsgHdr)) return;
    IshtpMsgHdr hdr {};
    memcpy(&hdr, buf, sizeof(hdr));
    uint32_t payLen = hdr.length;
    if (sizeof(hdr) + payLen > len) {
        payLen = len - static_cast<uint32_t>(sizeof(hdr));
    }
    const uint8_t *payload = buf + sizeof(hdr);

    if (hdr.fwAddr == 0 && hdr.hostAddr == 0) {
        handleHbmMessage(payload, payLen);
    } else if (hidFwAddr != 0 && hdr.fwAddr == hidFwAddr && hdr.hostAddr == kHostHidAddr) {
        if (hidReasmLen + payLen <= sizeof(hidReasmBuf)) {
            memcpy(hidReasmBuf + hidReasmLen, payload, payLen);
            hidReasmLen += payLen;
        }
        if (hdr.msgComplete) {
            handleHidMessage(hidReasmBuf, hidReasmLen);
            hidReasmLen = 0;
            // Replenish ISHTP flow control credit for next complete message
            sendFlowControl(hidFwAddr, kHostHidAddr);
        }
    }
}

void IntelISH::queryNextClientProps() {
    for (int addr = nextPropAddr + 1; addr < 256; addr++) {
        if (validAddrs[addr / 8] & (1U << (addr % 8))) {
            nextPropAddr = static_cast<int16_t>(addr);
            uint8_t req[4] = { HBM_CLIENT_PROPS_REQ, static_cast<uint8_t>(addr), 0, 0 };
            sendIshtp(0, 0, req, sizeof(req));
            return;
        }
    }
    if (hidFwAddr != 0) {
        uint8_t req[4] = { HBM_CLIENT_CONNECT_REQ, hidFwAddr, kHostHidAddr, 0 };
        sendIshtp(0, 0, req, sizeof(req));
        setState(IshState::HidConnectSent, "HID_CONNECT");
    } else {
        setState(IshState::Failed, "NO_HID_CLIENT");
    }
}

void IntelISH::handleHbmMessage(const uint8_t *payload, uint32_t len) {
    if (len < 1) return;
    uint8_t cmd = payload[0];

    if (cmd == HBM_HOST_START_RES) {
        hbmStarted = true;
        setProperty("HbmStarted", kOSBooleanTrue);
        uint8_t req[4] = { HBM_HOST_ENUM_REQ, 0, 0, 0 };
        sendIshtp(0, 0, req, sizeof(req));
        setState(IshState::HbmEnumSent, "HBM_ENUM");
    } else if (cmd == HBM_HOST_ENUM_RES && len >= 36) {
        memcpy(validAddrs, payload + 4, 32);
        nextPropAddr = 0;
        setState(IshState::HbmPropsQuery, "HBM_PROPS");
        queryNextClientProps();
    } else if (cmd == HBM_CLIENT_PROPS_RES && len >= 20) {
        uint8_t addr = payload[1];
        uint8_t status = payload[2];
        if (status == 0 && memcmp(payload + 4, kHidClientUuid, 16) == 0) {
            hidFwAddr = addr;
            setProperty("HIDFwAddr", hidFwAddr, 32);
            if (len >= 28) {
                uint32_t maxMsg = 0;
                memcpy(&maxMsg, payload + 24, 4);
                setProperty("HIDMaxMsgLen", maxMsg, 32);
            }
        }
        queryNextClientProps();
    } else if (cmd == HBM_CLIENT_CONNECT_RES && len >= 4) {
        if (payload[3] == 0) {
            // Grant initial host RX flow-control credits and wait briefly for FW TX credit
            sendFlowControl(hidFwAddr, kHostHidAddr);
            sendFlowControl(hidFwAddr, kHostHidAddr);
            if (fwFlowCredits > 0) {
                sendHostif(HOSTIF_DM_ENUM_DEVICES, 0, nullptr, 0);
                setState(IshState::HidEnumSent, "HID_ENUM");
            } else {
                setState(IshState::HidWaitCredit, "HID_WAIT_FC");
            }
        } else {
            setProperty("HidConnectStatus", payload[3], 32);
            setState(IshState::Failed, "HID_CONNECT_ERR");
        }
    } else if (cmd == HBM_FLOW_CONTROL && len >= 3) {
        if (hidFwAddr != 0 && payload[1] == hidFwAddr && payload[2] == kHostHidAddr) {
            fwFlowCredits++;
            setProperty("FwFlowCredits", fwFlowCredits, 32);
            if (state == IshState::HidWaitCredit) {
                sendHostif(HOSTIF_DM_ENUM_DEVICES, 0, nullptr, 0);
                setState(IshState::HidEnumSent, "HID_ENUM");
            }
        }
    }
}

void IntelISH::parseHidReportDescriptor(uint8_t devId, const uint8_t *desc, uint32_t len) {
    uint32_t usagePage = 0;
    uint8_t curReportId = 0;
    uint32_t reportSize = 0;
    uint32_t reportCount = 0;
    int32_t logicalMin = 0;

    uint32_t colDepth = 0;
    uint32_t accelDepth = 0;
    bool inAccelCollection = false;

    uint32_t inputBitPos[256];
    uint32_t featBitPos[256];
    bzero(inputBitPos, sizeof(inputBitPos));
    bzero(featBitPos, sizeof(featBitPos));

    uint32_t localUsages[64];
    uint32_t localUsageCount = 0;

    uint32_t i = 0;
    while (i < len) {
        uint8_t b = desc[i++];
        if (b == 0xFE) {
            if (i + 2 > len) break;
            uint8_t dsz = desc[i];
            i += 2U + dsz;
            continue;
        }
        uint32_t sizeCode = b & 0x03U;
        uint32_t itemSize = (sizeCode == 3) ? 4U : sizeCode;
        uint32_t itemType = (b >> 2) & 0x03U;
        uint32_t itemTag  = (b >> 4) & 0x0FU;

        if (i + itemSize > len) break;
        uint32_t uval = 0;
        for (uint32_t k = 0; k < itemSize; k++) {
            uval |= static_cast<uint32_t>(desc[i + k]) << (8U * k);
        }
        int32_t sval = static_cast<int32_t>(uval);
        if (itemSize == 1 && (uval & 0x80U)) sval = static_cast<int8_t>(uval);
        else if (itemSize == 2 && (uval & 0x8000U)) sval = static_cast<int16_t>(uval);
        i += itemSize;

        if (itemType == 1) { // Global
            if (itemTag == 0) usagePage = uval;
            else if (itemTag == 1) logicalMin = sval;
            else if (itemTag == 7) reportSize = uval;
            else if (itemTag == 8) {
                curReportId = static_cast<uint8_t>(uval);
                if (inputBitPos[curReportId] == 0) inputBitPos[curReportId] = 8;
                if (featBitPos[curReportId] == 0) featBitPos[curReportId] = 8;
            } else if (itemTag == 9) reportCount = uval;
        } else if (itemType == 2) { // Local
            if (itemTag == 0 && localUsageCount < 64) {
                localUsages[localUsageCount++] = uval;
            }
        } else if (itemType == 0) { // Main
            if (itemTag == 10) { // Collection
                colDepth++;
                if (!inAccelCollection) {
                    for (uint32_t u = 0; u < localUsageCount; u++) {
                        uint16_t page = (localUsages[u] > 0xFFFFU) ? static_cast<uint16_t>(localUsages[u] >> 16) : static_cast<uint16_t>(usagePage);
                        uint16_t uid  = static_cast<uint16_t>(localUsages[u] & 0xFFFFU);
                        if (page == 0x20 && uid == 0x0073) {
                            inAccelCollection = true;
                            accelDepth = colDepth;
                            accel.devId = devId;
                        }
                    }
                }
            } else if (itemTag == 12) { // End Collection
                if (inAccelCollection && colDepth == accelDepth) {
                    if (accel.xBitOffset && accel.yBitOffset && accel.zBitOffset) {
                        accel.found = true;
                    }
                    inAccelCollection = false;
                }
                if (colDepth > 0) colDepth--;
            } else if (itemTag == 8) { // Input
                uint32_t basePos = inputBitPos[curReportId];
                if (inAccelCollection) {
                    for (uint32_t c = 0; c < reportCount; c++) {
                        uint32_t u = (c < localUsageCount) ? localUsages[c] : (localUsageCount ? localUsages[localUsageCount - 1] : 0);
                        uint16_t page = (u > 0xFFFFU) ? static_cast<uint16_t>(u >> 16) : static_cast<uint16_t>(usagePage);
                        uint16_t u16  = static_cast<uint16_t>(u & 0x0FFFU);
                        if (page == 0x20) {
                            if (u16 == 0x0453) {
                                accel.reportId = curReportId;
                                accel.xBitOffset = static_cast<uint16_t>(basePos + c * reportSize);
                                accel.bitSize = static_cast<uint8_t>(reportSize);
                                accel.isSigned = (logicalMin < 0);
                            } else if (u16 == 0x0454) {
                                accel.yBitOffset = static_cast<uint16_t>(basePos + c * reportSize);
                            } else if (u16 == 0x0455) {
                                accel.zBitOffset = static_cast<uint16_t>(basePos + c * reportSize);
                            }
                        }
                    }
                    if (accel.xBitOffset && accel.yBitOffset && accel.zBitOffset) {
                        accel.found = true;
                    }
                }
                inputBitPos[curReportId] = basePos + reportSize * reportCount;
            } else if (itemTag == 11) { // Feature
                uint32_t basePos = featBitPos[curReportId];
                if (inAccelCollection) {
                    for (uint32_t c = 0; c < reportCount; c++) {
                        uint32_t u = (c < localUsageCount) ? localUsages[c] : (localUsageCount ? localUsages[localUsageCount - 1] : 0);
                        uint16_t page = (u > 0xFFFFU) ? static_cast<uint16_t>(u >> 16) : static_cast<uint16_t>(usagePage);
                        uint16_t u16  = static_cast<uint16_t>(u & 0x0FFFU);
                        if (page == 0x20) {
                            if (u16 == 0x0316) {
                                accel.featReportId = curReportId;
                                accel.repStateBitOff = static_cast<uint16_t>(basePos + c * reportSize);
                                accel.repStateBitSize = static_cast<uint8_t>(reportSize);
                                accel.repStateLogMin = logicalMin;
                            } else if (u16 == 0x0319) {
                                accel.featReportId = curReportId;
                                accel.powerStateBitOff = static_cast<uint16_t>(basePos + c * reportSize);
                                accel.powerStateBitSize = static_cast<uint8_t>(reportSize);
                                accel.powerStateLogMin = logicalMin;
                            } else if (u16 == 0x030E) {
                                accel.featReportId = curReportId;
                                accel.intervalBitOff = static_cast<uint16_t>(basePos + c * reportSize);
                                accel.intervalBitSize = static_cast<uint8_t>(reportSize);
                            }
                        }
                    }
                }
                featBitPos[curReportId] = basePos + reportSize * reportCount;
            }
            localUsageCount = 0;
        }
    }

    if (accel.found) {
        setProperty("AccelFound", kOSBooleanTrue);
        setProperty("AccelDevId", accel.devId, 32);
        setProperty("AccelReportId", accel.reportId, 32);
        setProperty("AccelBitSize", accel.bitSize, 32);
        setProperty("AccelXBitOff", accel.xBitOffset, 32);
        setProperty("AccelYBitOff", accel.yBitOffset, 32);
        setProperty("AccelZBitOff", accel.zBitOffset, 32);
        setProperty("AccelFeatRepId", accel.featReportId, 32);
    }
}

static int32_t extractField(const uint8_t *buf, uint32_t len, uint16_t bitOff, uint8_t bitSize, bool isSigned) {
    uint32_t byteOff = bitOff / 8U;
    uint32_t numBytes = (bitSize + 7U) / 8U;
    if (byteOff + numBytes > len || numBytes == 0 || numBytes > 4) return 0;
    uint32_t raw = 0;
    for (uint32_t i = 0; i < numBytes; i++) {
        raw |= static_cast<uint32_t>(buf[byteOff + i]) << (8U * i);
    }
    if (isSigned && bitSize < 32 && (raw & (1U << (bitSize - 1U)))) {
        raw |= (~0U << bitSize);
    }
    return static_cast<int32_t>(raw);
}

static void writeField(uint8_t *buf, uint32_t len, uint16_t bitOff, uint8_t bitSize, uint32_t val) {
    if (bitSize == 0 || (bitOff % 8U) != 0) return;
    uint32_t byteOff = bitOff / 8U;
    uint32_t numBytes = (bitSize + 7U) / 8U;
    if (byteOff + numBytes > len || numBytes == 0 || numBytes > 4) return;
    for (uint32_t i = 0; i < numBytes; i++) {
        buf[byteOff + i] = static_cast<uint8_t>((val >> (8U * i)) & 0xFFU);
    }
}

void IntelISH::applyAccelFeatureAndStart(const uint8_t *featBuf, uint32_t len) {
    if (len > 0 && len <= 112) {
        uint8_t mod[112];
        memcpy(mod, featBuf, len);
        if (accel.powerStateBitSize > 0) {
            uint32_t d0Val = (accel.powerStateLogMin == 0) ? 1U : 2U;
            writeField(mod, len, accel.powerStateBitOff, accel.powerStateBitSize, d0Val);
        }
        if (accel.repStateBitSize > 0) {
            uint32_t allEvVal = (accel.repStateLogMin == 0) ? 1U : 2U;
            writeField(mod, len, accel.repStateBitOff, accel.repStateBitSize, allEvVal);
        }
        if (accel.intervalBitSize >= 16) {
            writeField(mod, len, accel.intervalBitOff, accel.intervalBitSize, 200U);
        }
        sendHostif(HOSTIF_SET_FEATURE_REPORT, accel.devId, mod, static_cast<uint16_t>(len));
    }
    setState(IshState::Streaming, "STREAMING");
    uint8_t repId = accel.reportId;
    sendHostif(HOSTIF_GET_INPUT_REPORT, accel.devId, &repId, 1);
}

void IntelISH::updateOrientation() {
    int32_t ax = accelX < 0 ? -accelX : accelX;
    int32_t ay = accelY < 0 ? -accelY : accelY;
    int32_t az = accelZ < 0 ? -accelZ : accelZ;

    // Ignore flat on table (Z dominant)
    if (az > ax * 2 && az > ay * 2) return;

    int32_t rot = suggestedRot;
    if (ay > ax * 3 / 2) {
        rot = (accelY < 0) ? 0 : 180;
    } else if (ax > ay * 3 / 2) {
        rot = (accelX < 0) ? 90 : 270;
    }
    suggestedRot = rot;
    setProperty("SuggestedRotation", static_cast<uint32_t>(suggestedRot), 32);
}

void IntelISH::parseAccelInputReport(const uint8_t *report, uint32_t len) {
    if (!accel.found || len < 4) return;
    if (accel.reportId != 0 && report[0] != accel.reportId) return;

    accelX = extractField(report, len, accel.xBitOffset, accel.bitSize, accel.isSigned);
    accelY = extractField(report, len, accel.yBitOffset, accel.bitSize, accel.isSigned);
    accelZ = extractField(report, len, accel.zBitOffset, accel.bitSize, accel.isSigned);
    sampleCount++;

    setProperty("AccelX", static_cast<uint64_t>(static_cast<int64_t>(accelX)), 64);
    setProperty("AccelY", static_cast<uint64_t>(static_cast<int64_t>(accelY)), 64);
    setProperty("AccelZ", static_cast<uint64_t>(static_cast<int64_t>(accelZ)), 64);
    setProperty("SampleCount", sampleCount, 32);
    updateOrientation();
}

void IntelISH::handleHidMessage(const uint8_t *payload, uint32_t len) {
    if (len < sizeof(HostifMsgHdr)) return;
    HostifMsgHdr h {};
    memcpy(&h, payload, sizeof(h));
    uint8_t cmd = h.command & 0x7FU;
    const uint8_t *body = payload + sizeof(h);
    uint32_t bodyLen = len - static_cast<uint32_t>(sizeof(h));

    if (cmd == HOSTIF_DM_ENUM_DEVICES && bodyLen >= sizeof(IshDeviceInfo)) {
        char enumHex[100];
        formatHex(enumHex, sizeof(enumHex), body, bodyLen, 44);
        setProperty("HidEnumHex", enumHex);

        const uint8_t *entries = nullptr;
        uint32_t num = 0;
        uint32_t entrySz = static_cast<uint32_t>(sizeof(IshDeviceInfo)); // 9 bytes

        if (body[0] > 0 && body[0] <= 16 && bodyLen >= 1U + static_cast<uint32_t>(body[0]) * entrySz) {
            num = body[0];
            entries = body + 1;
        } else if (bodyLen % entrySz == 0) {
            num = bodyLen / entrySz;
            entries = body;
        } else if (bodyLen >= 4U + entrySz) {
            uint32_t n32 = 0;
            memcpy(&n32, body, 4);
            if (n32 > 0 && n32 <= 16 && bodyLen >= 4U + n32 * entrySz) {
                num = n32;
                entries = body + 4;
            }
        }

        if (num > 16) num = 16;
        numHidDevs = 0;
        for (uint32_t k = 0; k < num && entries != nullptr; k++) {
            IshDeviceInfo ent {};
            memcpy(&ent, entries + k * entrySz, entrySz);
            hidDevIds[numHidDevs++] = static_cast<uint8_t>(ent.devId);
        }
        setProperty("NumHIDDevices", numHidDevs, 32);
        curDescIdx = 0;
        if (numHidDevs > 0) {
            // Follow Linux ishtp-hid-client.c order: GET_HID_DESC then GET_REPORT_DESC
            setState(IshState::HidHidDescQuery, "HID_HID_DESC");
            sendHostif(HOSTIF_GET_HID_DESC, hidDevIds[0], nullptr, 0);
        } else {
            setState(IshState::Failed, "NO_HID_DEVS");
        }
    } else if (cmd == HOSTIF_GET_HID_DESC) {
        setState(IshState::HidReportDescQuery, "HID_REP_DESC");
        sendHostif(HOSTIF_GET_REPORT_DESC, h.deviceId, nullptr, 0);
    } else if (cmd == HOSTIF_GET_REPORT_DESC) {
        setProperty("LastDescLen", bodyLen, 32);
        if (!accel.found) {
            parseHidReportDescriptor(h.deviceId, body, bodyLen);
        }
        curDescIdx++;
        if (!accel.found && curDescIdx < numHidDevs) {
            setState(IshState::HidHidDescQuery, "HID_HID_DESC");
            sendHostif(HOSTIF_GET_HID_DESC, hidDevIds[curDescIdx], nullptr, 0);
        } else if (accel.found) {
            if (accel.featReportId != 0 && (accel.powerStateBitSize > 0 || accel.repStateBitSize > 0)) {
                setState(IshState::HidEnableAccel, "HID_ENABLE");
                uint8_t featId = accel.featReportId;
                sendHostif(HOSTIF_GET_FEATURE_REPORT, accel.devId, &featId, 1);
            } else {
                setState(IshState::Streaming, "STREAMING");
                uint8_t repId = accel.reportId;
                sendHostif(HOSTIF_GET_INPUT_REPORT, accel.devId, &repId, 1);
            }
        } else {
            setState(IshState::Failed, "NO_ACCEL_USAGE");
        }
    } else if (cmd == HOSTIF_GET_FEATURE_REPORT && state == IshState::HidEnableAccel) {
        applyAccelFeatureAndStart(body, bodyLen);
    } else if (cmd == HOSTIF_GET_INPUT_REPORT || cmd == HOSTIF_PUBLISH_INPUT) {
        if (h.deviceId == accel.devId) {
            parseAccelInputReport(body, bodyLen);
        }
    } else if (cmd == HOSTIF_PUBLISH_INPUT_LIST && h.deviceId == accel.devId && bodyLen >= 2) {
        uint32_t off = 0;
        while (off + 2 <= bodyLen) {
            uint16_t sz = static_cast<uint16_t>(body[off] | (body[off + 1] << 8));
            off += 2;
            if (sz == 0 || off + sz > bodyLen) break;
            parseAccelInputReport(body + off, sz);
            off += sz;
        }
    }
}

void IntelISH::onTimer(IOTimerEventSource *sender) {
    (void)sender;
    tickCount++;
    stateTicks++;

    if (!mmioBase) return;

    // Watchdog on txInFlight: if FW cleared HOST2ISH_DRBL without sending RX_CMPL_IND within ~300ms
    if (txInFlight) {
        txInFlightTicks++;
        if (txInFlightTicks >= 15 && (regRead32(IPC_REG_HOST2ISH_DRBL) & IPC_DRBL_BUSY_BIT) == 0) {
            txInFlight = false;
            txInFlightTicks = 0;
        }
    }

    // Drain incoming and pump TX FIFO in tight rounds (zero drops!)
    for (int round = 0; round < 6; round++) {
        uint32_t prevRx = rxCount;
        uint32_t prevTx = txCount;
        drainIncoming();
        flushTxQueue();
        if (rxCount == prevRx && txCount == prevTx) break;
        IODelay(150);
    }

    uint32_t nextMs = 30;
    switch (state) {
        case IshState::Init: {
            ishSetHostReady();
            ishWakeup();
            setState(IshState::WakeupWait, "WAKEUP_WAIT");
            nextMs = 30;
            break;
        }
        case IshState::WakeupWait: {
            uint32_t fwsts = regRead32(IPC_REG_ISH_HOST_FWSTS);
            if ((fwsts & (IPC_FWSTS_ILUP | IPC_FWSTS_ISHTP_READY)) == (IPC_FWSTS_ILUP | IPC_FWSTS_ISHTP_READY)) {
                updateRegDiagnostics();
                if (sendHbmStart()) {
                    setState(IshState::HbmStartSent, "HBM_START");
                }
            } else if (stateTicks >= 20) {
                updateRegDiagnostics();
                uint32_t resetId = 1U;
                if (enqueueIpc(buildMngHeader(MNG_RESET_NOTIFY, sizeof(uint32_t)), &resetId, sizeof(uint32_t), true)) {
                    setState(IshState::ResetSent, "RESET_SENT");
                }
            }
            nextMs = 30;
            break;
        }
        case IshState::ResetSent: {
            uint32_t fwsts = regRead32(IPC_REG_ISH_HOST_FWSTS);
            if (((fwsts & (IPC_FWSTS_ILUP | IPC_FWSTS_ISHTP_READY)) == (IPC_FWSTS_ILUP | IPC_FWSTS_ISHTP_READY)) || stateTicks >= 20) {
                updateRegDiagnostics();
                if (sendHbmStart()) {
                    setState(IshState::HbmStartSent, "HBM_START");
                }
            }
            nextMs = 30;
            break;
        }
        case IshState::WaitFwReady: {
            uint32_t fwsts = regRead32(IPC_REG_ISH_HOST_FWSTS);
            if (((fwsts & (IPC_FWSTS_ILUP | IPC_FWSTS_ISHTP_READY)) == (IPC_FWSTS_ILUP | IPC_FWSTS_ISHTP_READY)) || stateTicks >= 12) {
                updateRegDiagnostics();
                if (sendHbmStart()) {
                    setState(IshState::HbmStartSent, "HBM_START");
                }
            }
            nextMs = 25;
            break;
        }
        case IshState::HbmStartSent: {
            if (stateTicks == 25 && hbmRetries < 2) {
                hbmRetries++;
                updateRegDiagnostics();
                sendHbmStart();
            } else if (stateTicks > 80) {
                updateRegDiagnostics();
                nextMs = 200;
            } else {
                nextMs = 25;
            }
            break;
        }
        case IshState::HidWaitCredit: {
            // Fallback after ~300ms if FW didn't send unsolicited HBM_FLOW_CONTROL
            if (stateTicks >= 12) {
                sendHostif(HOSTIF_DM_ENUM_DEVICES, 0, nullptr, 0);
                setState(IshState::HidEnumSent, "HID_ENUM");
            }
            nextMs = 25;
            break;
        }
        case IshState::HbmEnumSent:
        case IshState::HbmPropsQuery:
        case IshState::HidConnectSent:
        case IshState::HidEnumSent:
        case IshState::HidHidDescQuery:
        case IshState::HidReportDescQuery: {
            if (stateTicks > 100) {
                updateRegDiagnostics();
                nextMs = 200;
            } else {
                nextMs = 20;
            }
            break;
        }
        case IshState::HidEnableAccel: {
            if (stateTicks >= 30) {
                setState(IshState::Streaming, "STREAMING");
                uint8_t repId = accel.reportId;
                sendHostif(HOSTIF_GET_INPUT_REPORT, accel.devId, &repId, 1);
            }
            nextMs = 25;
            break;
        }
        case IshState::Streaming: {
            pollReqCounter++;
            if (accel.found && (pollReqCounter % 4 == 0) && txUsed < 4) {
                uint8_t repId = accel.reportId;
                sendHostif(HOSTIF_GET_INPUT_REPORT, accel.devId, &repId, 1);
            }
            nextMs = 100; // 400ms accel poll cadence -> near-zero CPU
            break;
        }
        case IshState::Failed:
            nextMs = 2000;
            break;
    }

    // Flush anything newly queued by the state machine
    flushTxQueue();

    if (pollTimer) {
        pollTimer->setTimeoutMS(nextMs);
    }
}
