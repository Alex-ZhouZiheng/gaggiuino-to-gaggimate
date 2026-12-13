#if defined(ARDUINO_ARCH_STM32) && GM_LOG_LEVEL > 0 && GM_CONTROL_LOG

#include "GaggiuinoControlLog.h"

namespace coffee::control_log {
namespace {

SpscRing<ControlRecordV1, kRingCapacity> ring;
CaptureWindow window;
std::atomic<uint32_t> sinkDrops{0};
uint32_t nextSendMs = 0;
bool pacingInitialized = false;

// Static encode buffers owned exclusively by the single low-priority drain() task.
uint8_t scratchBin[kMaxDataBinBytes];
char frameLine[kMaxFrameChars + 2];

constexpr uint32_t kMinLineIntervalMs = 50u; // max 20 lines/s (up to 160 records/s)
constexpr size_t kMaxPopPerStep = 16u;

} // namespace

void pushRecord(const ControlRecordV1 &record) { ring.tryPush(record); }

uint32_t lostTotal() { return ring.lostTotal(); }

uint32_t sinkDropTotal() { return sinkDrops.load(std::memory_order_relaxed); }

void stepExport(uint32_t nowMs, bool (*sink)(const char *, size_t), uint32_t bootId, bool paused) {
    if (paused)
        return;

    // Drain IDLE records and fill up to one batch without spinning indefinitely.
    for (size_t i = 0; i < kMaxPopPerStep; ++i) {
        if (window.pendingRecords() >= kMaxBatchRecords || window.pendingEndFrames() > 0)
            break;
        ControlRecordV1 rec;
        if (!ring.tryPop(rec))
            break;
        window.onRecord(rec, bootId);
    }

    if (pacingInitialized && static_cast<int32_t>(nowMs - nextSendMs) < 0)
        return;

    if (window.pendingRecords() > 0) {
        ControlRecordV1 batch[kMaxBatchRecords];
        const size_t count = window.takeBatch(batch, kMaxBatchRecords, true);
        if (count > 0) {
            const size_t len = encodeDataFrame(frameLine, sizeof(frameLine), scratchBin, sizeof(scratchBin), bootId,
                                               ring.lostTotal(), batch, count);
            if (len > 0) {
                if (!sink || !sink(frameLine, len))
                    sinkDrops.fetch_add(1u, std::memory_order_relaxed);
            }
            nextSendMs = nowMs + kMinLineIntervalMs;
            pacingInitialized = true;
        }
        return;
    }

    WindowEndInfo endInfo{};
    if (window.takeEndFrame(endInfo, ring.lostTotal(), sinkDropTotal(), ring.highWater())) {
        const size_t len = encodeEndFrame(frameLine, sizeof(frameLine), endInfo);
        if (len > 0) {
            if (!sink || !sink(frameLine, len))
                sinkDrops.fetch_add(1u, std::memory_order_relaxed);
        }
        nextSendMs = nowMs + kMinLineIntervalMs;
        pacingInitialized = true;
    }
}

} // namespace coffee::control_log

#endif
