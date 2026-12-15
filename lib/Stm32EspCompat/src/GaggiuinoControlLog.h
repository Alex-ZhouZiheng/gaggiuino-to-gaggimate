#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>

namespace coffee::control_log {

constexpr uint8_t kDataFrameVersion = 2; // @C2; @C1 carried the 48-byte V1 record without the sample ages
constexpr uint8_t kEndFrameVersion = 1;  // @CE1
constexpr size_t kRecordBytes = 52;
constexpr size_t kMaxBatchRecords = 8;
constexpr size_t kRingCapacity = 1024;
constexpr size_t kPreRollCapacity = 32;
constexpr uint32_t kTailQuietUs = 2000000u;

// Maximum binary sizes:
//   @C2 : 12-byte header + 8 * 52 records + 4-byte CRC32 = 432 bytes -> 576 base64 chars -> 580 chars with "@C2 "
//   @CE1: 28-byte body + 4-byte CRC32 = 32 bytes -> 44 base64 chars -> 49 chars with "@CE1 "
constexpr size_t kMaxDataBinBytes = 12 + kMaxBatchRecords * kRecordBytes + 4;
constexpr size_t kEndBinBytes = 32;
constexpr size_t kMaxFrameChars = 4 + ((kMaxDataBinBytes + 2) / 3) * 4;

enum class Reason : uint8_t {
    Applied = 0,
    Fault = 1,
    StaleToken = 2,
    InvalidPressure = 3,
    InvalidPower = 4,
    PsmRejected = 5,
};

enum Flag : uint16_t {
    FLAG_FRESH = 1u << 0,
    FLAG_PRESSURE_VALID = 1u << 1,
    FLAG_RESET = 1u << 2,
    FLAG_TARE = 1u << 3,
    FLAG_UPDATED = 1u << 4,
    FLAG_COMMITTED = 1u << 5,
    FLAG_TOKEN_MISMATCH = 1u << 6,
    FLAG_FAULT_ACTIVE = 1u << 7,
    FLAG_PSM_QUALIFIED = 1u << 8,
    FLAG_PSM_AUTHORIZED = 1u << 9,
    FLAG_VALVE_OPEN = 1u << 10,
    FLAG_COUNTERS_VALID = 1u << 11,
    FLAG_SAMPLE_TIME_VALID = 1u << 12,
    FLAG_CONFIG_CHANGED = 1u << 13,
    FLAG_COUNTER_SATURATED = 1u << 14,
    FLAG_SAMPLE_AGE_VALID = 1u << 15,
};

struct ControlRecordV2 {
    uint32_t timeUs;
    uint32_t seq;
    uint16_t elapsedUs;
    uint16_t sampleTimeUs;
    float pressureAvg;
    float pressureCtrl;
    float targetPressure;
    float targetFlow;
    float filteredTarget;
    float targetDerivative;
    float requestedPower;
    uint8_t mode;
    uint8_t duty;
    uint8_t fired;
    uint8_t skipped;
    uint8_t busy;
    uint8_t reason;
    uint16_t flags;
    // Age of the pressure this cycle used, at consumeAverage(): mean over the averaged window's readings, and of the
    // newest reading (us, saturated at 65535). Valid with FLAG_SAMPLE_AGE_VALID.
    uint16_t sampleAgeUs;
    uint16_t newestAgeUs;
};

static_assert(sizeof(ControlRecordV2) == kRecordBytes, "ControlRecordV2 must be 52 bytes");
static_assert(sizeof(float) == 4, "float must be 32-bit");
static_assert(std::numeric_limits<float>::is_iec559, "float must be IEEE-754");
static_assert(std::is_trivially_copyable_v<ControlRecordV2>, "ControlRecordV2 must be trivially copyable");

inline uint16_t saturateU16(uint64_t value) {
    return value > 65535u ? static_cast<uint16_t>(65535u) : static_cast<uint16_t>(value);
}

inline uint8_t saturateU8(uint32_t value, bool &saturated) {
    if (value > 255u) {
        saturated = true;
        return 255u;
    }
    return static_cast<uint8_t>(value);
}

inline void writeU16LE(uint8_t *dst, uint16_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline void writeU32LE(uint8_t *dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void writeF32LE(uint8_t *dst, float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    writeU32LE(dst, bits);
}

inline void encodeRecord(uint8_t *dst, const ControlRecordV2 &r) {
    writeU32LE(dst + 0, r.timeUs);
    writeU32LE(dst + 4, r.seq);
    writeU16LE(dst + 8, r.elapsedUs);
    writeU16LE(dst + 10, r.sampleTimeUs);
    writeF32LE(dst + 12, r.pressureAvg);
    writeF32LE(dst + 16, r.pressureCtrl);
    writeF32LE(dst + 20, r.targetPressure);
    writeF32LE(dst + 24, r.targetFlow);
    writeF32LE(dst + 28, r.filteredTarget);
    writeF32LE(dst + 32, r.targetDerivative);
    writeF32LE(dst + 36, r.requestedPower);
    dst[40] = r.mode;
    dst[41] = r.duty;
    dst[42] = r.fired;
    dst[43] = r.skipped;
    dst[44] = r.busy;
    dst[45] = r.reason;
    writeU16LE(dst + 46, r.flags);
    writeU16LE(dst + 48, r.sampleAgeUs);
    writeU16LE(dst + 50, r.newestAgeUs);
}

// CRC-32/ISO-HDLC (polynomial 0xEDB88320, init 0xFFFFFFFF, final XOR 0xFFFFFFFF), matches Python zlib.crc32.
inline uint32_t crc32(const uint8_t *data, size_t len) {
    static constexpr uint32_t kTable[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu,
        0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
    };
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        crc = (crc >> 4) ^ kTable[crc & 0x0Fu];
        crc = (crc >> 4) ^ kTable[crc & 0x0Fu];
    }
    return crc ^ 0xFFFFFFFFu;
}

inline size_t base64Encode(const uint8_t *src, size_t len, char *dst, size_t dstCap) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const size_t needed = ((len + 2) / 3) * 4;
    if (dstCap < needed)
        return 0;
    size_t out = 0;
    size_t i = 0;
    while (i + 3 <= len) {
        const uint32_t triple = (static_cast<uint32_t>(src[i]) << 16) |
                                (static_cast<uint32_t>(src[i + 1]) << 8) |
                                static_cast<uint32_t>(src[i + 2]);
        dst[out++] = kAlphabet[(triple >> 18) & 0x3Fu];
        dst[out++] = kAlphabet[(triple >> 12) & 0x3Fu];
        dst[out++] = kAlphabet[(triple >> 6) & 0x3Fu];
        dst[out++] = kAlphabet[triple & 0x3Fu];
        i += 3;
    }
    const size_t rem = len - i;
    if (rem == 1) {
        const uint32_t triple = static_cast<uint32_t>(src[i]) << 16;
        dst[out++] = kAlphabet[(triple >> 18) & 0x3Fu];
        dst[out++] = kAlphabet[(triple >> 12) & 0x3Fu];
        dst[out++] = '=';
        dst[out++] = '=';
    } else if (rem == 2) {
        const uint32_t triple = (static_cast<uint32_t>(src[i]) << 16) |
                                (static_cast<uint32_t>(src[i + 1]) << 8);
        dst[out++] = kAlphabet[(triple >> 18) & 0x3Fu];
        dst[out++] = kAlphabet[(triple >> 12) & 0x3Fu];
        dst[out++] = kAlphabet[(triple >> 6) & 0x3Fu];
        dst[out++] = '=';
    }
    return out;
}

// Encodes "@C2 <base64>" into `line` (no trailing newline, NUL-terminated if space permits).
// Returns character count excluding NUL, or 0 on error.
inline size_t encodeDataFrame(char *line, size_t lineCap, uint8_t *scratchBin, size_t scratchCap,
                              uint32_t bootId, uint32_t lostTotal,
                              const ControlRecordV2 *records, size_t count) {
    if (count == 0 || count > kMaxBatchRecords)
        return 0;
    const size_t payloadLen = 12 + count * kRecordBytes;
    const size_t binLen = payloadLen + 4;
    if (scratchCap < binLen)
        return 0;
    scratchBin[0] = kDataFrameVersion;
    scratchBin[1] = static_cast<uint8_t>(count);
    writeU16LE(scratchBin + 2, 0);
    writeU32LE(scratchBin + 4, bootId);
    writeU32LE(scratchBin + 8, lostTotal);
    for (size_t i = 0; i < count; ++i) {
        encodeRecord(scratchBin + 12 + i * kRecordBytes, records[i]);
    }
    writeU32LE(scratchBin + payloadLen, crc32(scratchBin, payloadLen));

    const size_t b64Len = ((binLen + 2) / 3) * 4;
    if (lineCap < 4 + b64Len + 1)
        return 0;
    line[0] = '@';
    line[1] = 'C';
    line[2] = '2';
    line[3] = ' ';
    const size_t written = base64Encode(scratchBin, binLen, line + 4, lineCap - 5);
    if (written == 0)
        return 0;
    line[4 + written] = '\0';
    return 4 + written;
}

struct WindowEndInfo {
    uint32_t bootId;
    uint32_t firstSeq;
    uint32_t lastSeq;
    uint32_t lostTotal;
    uint32_t sinkDropTotal;
    uint32_t ringHighWater;
};

// Encodes "@CE1 <base64>" into `line` (no trailing newline, NUL-terminated).
inline size_t encodeEndFrame(char *line, size_t lineCap, const WindowEndInfo &info) {
    uint8_t bin[kEndBinBytes];
    bin[0] = kEndFrameVersion;
    bin[1] = 0;
    writeU16LE(bin + 2, 0);
    writeU32LE(bin + 4, info.bootId);
    writeU32LE(bin + 8, info.firstSeq);
    writeU32LE(bin + 12, info.lastSeq);
    writeU32LE(bin + 16, info.lostTotal);
    writeU32LE(bin + 20, info.sinkDropTotal);
    writeU32LE(bin + 24, info.ringHighWater);
    writeU32LE(bin + 28, crc32(bin, 28));

    const size_t b64Len = ((kEndBinBytes + 2) / 3) * 4;
    if (lineCap < 5 + b64Len + 1)
        return 0;
    line[0] = '@';
    line[1] = 'C';
    line[2] = 'E';
    line[3] = '1';
    line[4] = ' ';
    const size_t written = base64Encode(bin, kEndBinBytes, line + 5, lineCap - 6);
    if (written == 0)
        return 0;
    line[5 + written] = '\0';
    return 5 + written;
}

// Single-producer, single-consumer lock-free ring buffer. Full -> drop newest.
template <typename Record, size_t Capacity>
class SpscRing {
  public:
    static_assert(Capacity > 0, "Capacity must be > 0");
    static_assert(std::atomic<uint32_t>::is_always_lock_free, "uint32_t atomic must be lock-free");

    static constexpr uint32_t kSlots = static_cast<uint32_t>(Capacity + 1);

    bool tryPush(const Record &record) {
        const uint32_t write = _head.load(std::memory_order_relaxed);
        const uint32_t next = increment(write);
        const uint32_t read = _tail.load(std::memory_order_acquire);
        if (next == read) {
            _lostTotal.fetch_add(1u, std::memory_order_relaxed);
            return false;
        }
        _records[write] = record;
        _head.store(next, std::memory_order_release);

        const uint32_t used = (next >= read) ? (next - read) : (kSlots - read + next);
        const uint32_t hw = _highWater.load(std::memory_order_relaxed);
        if (used > hw)
            _highWater.store(used, std::memory_order_relaxed);
        return true;
    }

    bool tryPop(Record &out) {
        const uint32_t read = _tail.load(std::memory_order_relaxed);
        if (read == _head.load(std::memory_order_acquire))
            return false;
        out = _records[read];
        _tail.store(increment(read), std::memory_order_release);
        return true;
    }

    bool empty() const {
        return _tail.load(std::memory_order_acquire) == _head.load(std::memory_order_acquire);
    }

    uint32_t size() const {
        const uint32_t write = _head.load(std::memory_order_acquire);
        const uint32_t read = _tail.load(std::memory_order_acquire);
        return (write >= read) ? (write - read) : (kSlots - read + write);
    }

    uint32_t lostTotal() const { return _lostTotal.load(std::memory_order_relaxed); }
    uint32_t highWater() const { return _highWater.load(std::memory_order_relaxed); }

    void reset() {
        _head.store(0, std::memory_order_relaxed);
        _tail.store(0, std::memory_order_relaxed);
        _lostTotal.store(0, std::memory_order_relaxed);
        _highWater.store(0, std::memory_order_relaxed);
    }

  private:
    static uint32_t increment(uint32_t idx) { return (idx + 1u == kSlots) ? 0u : (idx + 1u); }

    std::atomic<uint32_t> _head{0};
    std::atomic<uint32_t> _tail{0};
    std::atomic<uint32_t> _lostTotal{0};
    std::atomic<uint32_t> _highWater{0};
    Record _records[kSlots]{};
};

// Tracks cumulative uint32_t PSM counters and produces uint8_t per-cycle deltas.
struct CounterSnapshot {
    uint32_t fired = 0;
    uint32_t skipped = 0;
    uint32_t busy = 0;
};

struct CounterDelta {
    uint8_t fired = 0;
    uint8_t skipped = 0;
    uint8_t busy = 0;
    bool valid = false;
    bool saturated = false;
};

class CounterTracker {
  public:
    CounterDelta update(const CounterSnapshot &cur) {
        CounterDelta out{};
        if (!_hasPrev) {
            _prev = cur;
            _hasPrev = true;
            return out;
        }
        const uint32_t dFired = cur.fired - _prev.fired;
        const uint32_t dSkipped = cur.skipped - _prev.skipped;
        const uint32_t dBusy = cur.busy - _prev.busy;
        _prev = cur;
        bool sat = false;
        out.fired = saturateU8(dFired, sat);
        out.skipped = saturateU8(dSkipped, sat);
        out.busy = saturateU8(dBusy, sat);
        out.valid = true;
        out.saturated = sat;
        return out;
    }

    void reset() {
        _hasPrev = false;
        _prev = {};
    }

  private:
    bool _hasPrev = false;
    CounterSnapshot _prev{};
};

// Consumer-side capture window state machine:
//   - IDLE: buffers up to kPreRollCapacity recent records (overwriting oldest, not counted as lost).
//   - ACTIVE: flushes pre-roll then streams records in batches of up to kMaxBatchRecords.
//   - After kTailQuietUs of continuous inactivity, flushes remaining records and emits @CE1 twice.
class CaptureWindow {
  public:
    enum class State : uint8_t { Idle, Active };

    bool isActive() const { return _state == State::Active; }
    size_t pendingRecords() const { return _outCount; }
    uint8_t pendingEndFrames() const { return _pendingEndFrames; }
    const WindowEndInfo &lastEndInfo() const { return _endInfo; }
    size_t preRollCount() const { return _preCount; }

    void reset() {
        _state = State::Idle;
        _preHead = _preCount = 0;
        _outHead = _outCount = 0;
        _pendingEndFrames = 0;
        _prevFaultActive = false;
        _firstSeq = _lastSeq = _lastActiveTimeUs = 0;
        _endInfo = {};
    }

    // Feed one popped record from the ring buffer.
    // `bootId` is recorded for the closing @CE1; live counters (lostTotal, sinkDropTotal, ringHighWater)
    // are sampled at takeEndFrame() time so drops during the final batch or first @CE1 are reflected.
    void onRecord(const ControlRecordV2 &r, uint32_t bootId) {
        const bool faultActive = (r.flags & FLAG_FAULT_ACTIVE) != 0;
        const bool faultChanged = (faultActive != _prevFaultActive);
        _prevFaultActive = faultActive;

        const bool active = (r.mode != 0) ||
                            (std::isfinite(r.requestedPower) && r.requestedPower > 0.0f) ||
                            (r.duty > 0) ||
                            (r.fired > 0) ||
                            faultChanged;

        if (_state == State::Idle) {
            if (!active) {
                pushPreRoll(r);
                return;
            }
            // Transition IDLE -> ACTIVE: emit pre-roll then this record.
            _state = State::Active;
            _lastActiveTimeUs = r.timeUs;
            if (_preCount > 0) {
                const size_t oldest = (_preHead + kPreRollCapacity - _preCount) % kPreRollCapacity;
                _firstSeq = _preRoll[oldest].seq;
                for (size_t i = 0; i < _preCount; ++i) {
                    const ControlRecordV2 &pr = _preRoll[(oldest + i) % kPreRollCapacity];
                    enqueueOut(pr);
                    _lastSeq = pr.seq;
                }
                _preHead = _preCount = 0;
            } else {
                _firstSeq = r.seq;
            }
            enqueueOut(r);
            _lastSeq = r.seq;
            return;
        }

        // State::Active
        enqueueOut(r);
        _lastSeq = r.seq;
        if (active) {
            _lastActiveTimeUs = r.timeUs;
            return;
        }
        const uint32_t quietUs = r.timeUs - _lastActiveTimeUs;
        if (quietUs >= kTailQuietUs) {
            _endInfo.bootId = bootId;
            _endInfo.firstSeq = _firstSeq;
            _endInfo.lastSeq = _lastSeq;
            _endInfo.lostTotal = 0;
            _endInfo.sinkDropTotal = 0;
            _endInfo.ringHighWater = 0;
            _pendingEndFrames = 2;
            _state = State::Idle;
            _preHead = _preCount = 0;
        }
    }

    // Pop up to `maxCount` (<= kMaxBatchRecords) records for a @C2 batch.
    // If `flushPartial` is false, waits until at least kMaxBatchRecords are ready (unless closing/idle).
    size_t takeBatch(ControlRecordV2 *dst, size_t maxCount, bool flushPartial) {
        if (_outCount == 0)
            return 0;
        if (maxCount > kMaxBatchRecords)
            maxCount = kMaxBatchRecords;
        if (!flushPartial && _state == State::Active && _outCount < maxCount)
            return 0;
        const size_t n = _outCount < maxCount ? _outCount : maxCount;
        for (size_t i = 0; i < n; ++i) {
            dst[i] = _outQueue[_outHead];
            _outHead = (_outHead + 1) % kOutQueueCapacity;
            --_outCount;
        }
        return n;
    }

    // Returns true if a @CE1 frame should be emitted now (only after all data records are drained).
    // Populates live lostTotal / sinkDropTotal / ringHighWater at emit time.
    bool takeEndFrame(WindowEndInfo &out, uint32_t lostTotal, uint32_t sinkDropTotal, uint32_t ringHighWater) {
        if (_outCount > 0 || _pendingEndFrames == 0)
            return false;
        _endInfo.lostTotal = lostTotal;
        _endInfo.sinkDropTotal = sinkDropTotal;
        _endInfo.ringHighWater = ringHighWater;
        out = _endInfo;
        --_pendingEndFrames;
        return true;
    }

  private:
    static constexpr size_t kOutQueueCapacity = kPreRollCapacity + kMaxBatchRecords + 8;

    void pushPreRoll(const ControlRecordV2 &r) {
        _preRoll[_preHead] = r;
        _preHead = (_preHead + 1) % kPreRollCapacity;
        if (_preCount < kPreRollCapacity)
            ++_preCount;
    }

    void enqueueOut(const ControlRecordV2 &r) {
        if (_outCount == kOutQueueCapacity) {
            // Should not happen when consumer drains before feeding more, but guard safely by dropping oldest queued.
            _outHead = (_outHead + 1) % kOutQueueCapacity;
            --_outCount;
        }
        const size_t tail = (_outHead + _outCount) % kOutQueueCapacity;
        _outQueue[tail] = r;
        ++_outCount;
    }

    State _state = State::Idle;
    ControlRecordV2 _preRoll[kPreRollCapacity]{};
    size_t _preHead = 0;
    size_t _preCount = 0;

    ControlRecordV2 _outQueue[kOutQueueCapacity]{};
    size_t _outHead = 0;
    size_t _outCount = 0;

    bool _prevFaultActive = false;
    uint32_t _firstSeq = 0;
    uint32_t _lastSeq = 0;
    uint32_t _lastActiveTimeUs = 0;

    uint8_t _pendingEndFrames = 0;
    WindowEndInfo _endInfo{};
};

#ifndef ARDUINO_ARCH_STM32
// Native-test-only decoders to verify round-trip encoding without adding dead code to firmware.
inline uint16_t readU16LE(const uint8_t *src) {
    return static_cast<uint16_t>(src[0]) | (static_cast<uint16_t>(src[1]) << 8);
}

inline uint32_t readU32LE(const uint8_t *src) {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8) |
           (static_cast<uint32_t>(src[2]) << 16) |
           (static_cast<uint32_t>(src[3]) << 24);
}

inline float readF32LE(const uint8_t *src) {
    const uint32_t bits = readU32LE(src);
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

inline ControlRecordV2 decodeRecord(const uint8_t *src) {
    ControlRecordV2 r{};
    r.timeUs = readU32LE(src + 0);
    r.seq = readU32LE(src + 4);
    r.elapsedUs = readU16LE(src + 8);
    r.sampleTimeUs = readU16LE(src + 10);
    r.pressureAvg = readF32LE(src + 12);
    r.pressureCtrl = readF32LE(src + 16);
    r.targetPressure = readF32LE(src + 20);
    r.targetFlow = readF32LE(src + 24);
    r.filteredTarget = readF32LE(src + 28);
    r.targetDerivative = readF32LE(src + 32);
    r.requestedPower = readF32LE(src + 36);
    r.mode = src[40];
    r.duty = src[41];
    r.fired = src[42];
    r.skipped = src[43];
    r.busy = src[44];
    r.reason = src[45];
    r.flags = readU16LE(src + 46);
    r.sampleAgeUs = readU16LE(src + 48);
    r.newestAgeUs = readU16LE(src + 50);
    return r;
}
#endif

// Firmware-side runtime entry points (implemented in GaggiuinoControlLog.cpp when GM_CONTROL_LOG=1).
#if defined(ARDUINO_ARCH_STM32) && GM_LOG_LEVEL > 0 && GM_CONTROL_LOG
void pushRecord(const ControlRecordV2 &record);
uint32_t lostTotal();
uint32_t sinkDropTotal();
void stepExport(uint32_t nowMs, bool (*sink)(const char *, size_t), uint32_t bootId, bool paused);
#endif

} // namespace coffee::control_log
