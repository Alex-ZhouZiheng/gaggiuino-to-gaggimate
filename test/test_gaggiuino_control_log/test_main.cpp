#include <unity.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>

#include "../../lib/Stm32EspCompat/src/GaggiuinoControlLog.h"
#include "../../lib/Stm32EspCompat/src/GaggiuinoControlTiming.h"
#include "golden_frames.h"

using namespace coffee::control_log;
using namespace coffee::control_timing;

namespace {

uint32_t floatBits(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

ControlRecordV2 makeGoldenRecord() {
    ControlRecordV2 r{};
    r.timeUs = 0x12345678u;
    r.seq = 42u;
    r.elapsedUs = 17000u;
    r.sampleTimeUs = 16850u;
    r.pressureAvg = 3.25f;
    r.pressureCtrl = 3.125f;
    r.targetPressure = 6.5f;
    r.targetFlow = 2.25f;
    r.filteredTarget = 4.75f;
    r.targetDerivative = -1.5f;
    r.requestedPower = 37.5f;
    r.mode = 1u;
    r.duty = 37u;
    r.fired = 2u;
    r.skipped = 3u;
    r.busy = 1u;
    r.reason = static_cast<uint8_t>(Reason::Applied);
    r.flags = FLAG_FRESH | FLAG_PRESSURE_VALID | FLAG_UPDATED | FLAG_COMMITTED | FLAG_PSM_QUALIFIED |
              FLAG_PSM_AUTHORIZED | FLAG_VALVE_OPEN | FLAG_COUNTERS_VALID | FLAG_SAMPLE_TIME_VALID |
              FLAG_SAMPLE_AGE_VALID;
    r.sampleAgeUs = 9500u;
    r.newestAgeUs = 1200u;
    return r;
}

ControlRecordV2 makeIdleRecord(uint32_t seq, uint32_t timeUs, uint16_t flags = 0) {
    ControlRecordV2 r{};
    r.timeUs = timeUs;
    r.seq = seq;
    r.elapsedUs = 17000u;
    r.requestedPower = 0.0f;
    r.mode = 0u;
    r.duty = 0u;
    r.fired = 0u;
    r.flags = flags;
    return r;
}

} // namespace

static void test_record_layout_and_roundtrip() {
    TEST_ASSERT_EQUAL_UINT(52u, sizeof(ControlRecordV2));
    TEST_ASSERT_EQUAL_UINT(52u, kRecordBytes);

    ControlRecordV2 in = makeGoldenRecord();
    uint8_t raw[kRecordBytes]{};
    encodeRecord(raw, in);
    const ControlRecordV2 out = decodeRecord(raw);

    TEST_ASSERT_EQUAL_UINT32(in.timeUs, out.timeUs);
    TEST_ASSERT_EQUAL_UINT32(in.seq, out.seq);
    TEST_ASSERT_EQUAL_UINT16(in.elapsedUs, out.elapsedUs);
    TEST_ASSERT_EQUAL_UINT16(in.sampleTimeUs, out.sampleTimeUs);
    TEST_ASSERT_EQUAL_HEX32(floatBits(in.pressureAvg), floatBits(out.pressureAvg));
    TEST_ASSERT_EQUAL_HEX32(floatBits(in.pressureCtrl), floatBits(out.pressureCtrl));
    TEST_ASSERT_EQUAL_HEX32(floatBits(in.targetPressure), floatBits(out.targetPressure));
    TEST_ASSERT_EQUAL_HEX32(floatBits(in.targetFlow), floatBits(out.targetFlow));
    TEST_ASSERT_EQUAL_HEX32(floatBits(in.filteredTarget), floatBits(out.filteredTarget));
    TEST_ASSERT_EQUAL_HEX32(floatBits(in.targetDerivative), floatBits(out.targetDerivative));
    TEST_ASSERT_EQUAL_HEX32(floatBits(in.requestedPower), floatBits(out.requestedPower));
    TEST_ASSERT_EQUAL_UINT8(in.mode, out.mode);
    TEST_ASSERT_EQUAL_UINT8(in.duty, out.duty);
    TEST_ASSERT_EQUAL_UINT8(in.fired, out.fired);
    TEST_ASSERT_EQUAL_UINT8(in.skipped, out.skipped);
    TEST_ASSERT_EQUAL_UINT8(in.busy, out.busy);
    TEST_ASSERT_EQUAL_UINT8(in.reason, out.reason);
    TEST_ASSERT_EQUAL_HEX16(in.flags, out.flags);
    TEST_ASSERT_EQUAL_UINT16(in.sampleAgeUs, out.sampleAgeUs);
    TEST_ASSERT_EQUAL_UINT16(in.newestAgeUs, out.newestAgeUs);

    // Quiet NaN requestedPower must round-trip bitwise identically.
    in.requestedPower = std::numeric_limits<float>::quiet_NaN();
    encodeRecord(raw, in);
    const ControlRecordV2 outNan = decodeRecord(raw);
    TEST_ASSERT_TRUE(std::isnan(outNan.requestedPower));
    TEST_ASSERT_EQUAL_HEX32(floatBits(in.requestedPower), floatBits(outNan.requestedPower));
}

static void test_crc32_known_vector() {
    const uint8_t msg[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, crc32(msg, sizeof(msg)));
    TEST_ASSERT_EQUAL_HEX32(0x00000000u, crc32(msg, 0));
}

static void test_base64_known_vectors() {
    struct Vec {
        const char *in;
        const char *expected;
    };
    const Vec vecs[] = {
        {"", ""},
        {"f", "Zg=="},
        {"fo", "Zm8="},
        {"foo", "Zm9v"},
        {"foob", "Zm9vYg=="},
        {"fooba", "Zm9vYmE="},
        {"foobar", "Zm9vYmFy"},
    };
    for (const auto &v : vecs) {
        char out[32]{};
        const size_t n = base64Encode(reinterpret_cast<const uint8_t *>(v.in), std::strlen(v.in), out, sizeof(out));
        out[n] = '\0';
        TEST_ASSERT_EQUAL_UINT(std::strlen(v.expected), n);
        TEST_ASSERT_EQUAL_STRING(v.expected, out);
    }
}

static void test_golden_c2_and_ce1_frames() {
    // Shared golden vectors from golden_frames.h (also parsed by test/test_gaggiuino_control_log.py).
    const ControlRecordV2 r = makeGoldenRecord();
    uint8_t scratch[kMaxDataBinBytes]{};
    char line[kMaxFrameChars + 2]{};
    const size_t len = encodeDataFrame(line, sizeof(line), scratch, sizeof(scratch), 7u, 2u, &r, 1u);
    TEST_ASSERT_EQUAL_UINT(std::strlen(kGoldenC2), len);
    TEST_ASSERT_EQUAL_STRING(kGoldenC2, line);

    WindowEndInfo info{};
    info.bootId = 7u;
    info.firstSeq = 10u;
    info.lastSeq = 42u;
    info.lostTotal = 2u;
    info.sinkDropTotal = 1u;
    info.ringHighWater = 128u;
    const size_t endLen = encodeEndFrame(line, sizeof(line), info);
    TEST_ASSERT_EQUAL_UINT(std::strlen(kGoldenCE1), endLen);
    TEST_ASSERT_EQUAL_STRING(kGoldenCE1, line);

    // 8-record batch fits well inside UartTransport::MAX_DATAGRAM (1040).
    ControlRecordV2 batch[kMaxBatchRecords];
    for (size_t i = 0; i < kMaxBatchRecords; ++i) {
        batch[i] = r;
        batch[i].seq = static_cast<uint32_t>(100 + i);
    }
    const size_t maxLen = encodeDataFrame(line, sizeof(line), scratch, sizeof(scratch), 7u, 2u, batch, kMaxBatchRecords);
    TEST_ASSERT_EQUAL_UINT(580u, maxLen);
    TEST_ASSERT_TRUE(maxLen + 1 <= 1040u);
}

static void test_ring_empty_full_wrap_and_loss() {
    SpscRing<ControlRecordV2, 4> ring;
    ControlRecordV2 out{};
    TEST_ASSERT_TRUE(ring.empty());
    TEST_ASSERT_FALSE(ring.tryPop(out));
    TEST_ASSERT_EQUAL_UINT32(0u, ring.lostTotal());

    // Fill to capacity (4).
    for (uint32_t i = 1; i <= 4; ++i) {
        TEST_ASSERT_TRUE(ring.tryPush(makeIdleRecord(i, i * 1000u)));
    }
    TEST_ASSERT_EQUAL_UINT32(4u, ring.size());
    TEST_ASSERT_EQUAL_UINT32(4u, ring.highWater());

    // Overflow drops newest and preserves oldest.
    TEST_ASSERT_FALSE(ring.tryPush(makeIdleRecord(5, 5000u)));
    TEST_ASSERT_FALSE(ring.tryPush(makeIdleRecord(6, 6000u)));
    TEST_ASSERT_EQUAL_UINT32(2u, ring.lostTotal());

    // Pop 2 (seq 1, 2), push 2 (seq 7, 8) to exercise wrap-around.
    TEST_ASSERT_TRUE(ring.tryPop(out));
    TEST_ASSERT_EQUAL_UINT32(1u, out.seq);
    TEST_ASSERT_TRUE(ring.tryPop(out));
    TEST_ASSERT_EQUAL_UINT32(2u, out.seq);

    TEST_ASSERT_TRUE(ring.tryPush(makeIdleRecord(7, 7000u)));
    TEST_ASSERT_TRUE(ring.tryPush(makeIdleRecord(8, 8000u)));
    TEST_ASSERT_FALSE(ring.tryPush(makeIdleRecord(9, 9000u)));
    TEST_ASSERT_EQUAL_UINT32(3u, ring.lostTotal());

    const uint32_t expectedSeqs[] = {3u, 4u, 7u, 8u};
    for (uint32_t exp : expectedSeqs) {
        TEST_ASSERT_TRUE(ring.tryPop(out));
        TEST_ASSERT_EQUAL_UINT32(exp, out.seq);
    }
    TEST_ASSERT_TRUE(ring.empty());
    TEST_ASSERT_FALSE(ring.tryPop(out));
}

static void test_counter_tracker_report_reset_wrap_first_saturation() {
    CounterTracker tracker;

    // First cycle establishes baseline only.
    CounterDelta d0 = tracker.update({10u, 20u, 1u});
    TEST_ASSERT_FALSE(d0.valid);
    TEST_ASSERT_FALSE(d0.saturated);

    // Simulate report() moving stats into reportedBase and zeroing stats: cumulative sum stays continuous.
    CounterSnapshot reportedBase{0u, 0u, 0u};
    CounterSnapshot stats{15u, 24u, 2u};
    auto readCumulative = [&]() -> CounterSnapshot {
        return {reportedBase.fired + stats.fired, reportedBase.skipped + stats.skipped, reportedBase.busy + stats.busy};
    };

    CounterDelta d1 = tracker.update(readCumulative());
    TEST_ASSERT_TRUE(d1.valid);
    TEST_ASSERT_FALSE(d1.saturated);
    TEST_ASSERT_EQUAL_UINT8(5u, d1.fired);
    TEST_ASSERT_EQUAL_UINT8(4u, d1.skipped);
    TEST_ASSERT_EQUAL_UINT8(1u, d1.busy);

    // report() clears stats after accumulating into reportedBase.
    reportedBase.fired += stats.fired;
    reportedBase.skipped += stats.skipped;
    reportedBase.busy += stats.busy;
    stats = {3u, 7u, 0u};

    CounterDelta d2 = tracker.update(readCumulative());
    TEST_ASSERT_TRUE(d2.valid);
    TEST_ASSERT_FALSE(d2.saturated);
    TEST_ASSERT_EQUAL_UINT8(3u, d2.fired);
    TEST_ASSERT_EQUAL_UINT8(7u, d2.skipped);
    TEST_ASSERT_EQUAL_UINT8(0u, d2.busy);

    // uint32_t wrap-around.
    tracker.reset();
    TEST_ASSERT_FALSE(tracker.update({0xFFFFFFFEu, 0xFFFFFFFFu, 0xFFFFFFF0u}).valid);
    CounterDelta dWrap = tracker.update({3u, 1u, 0xFFFFFFF5u});
    TEST_ASSERT_TRUE(dWrap.valid);
    TEST_ASSERT_FALSE(dWrap.saturated);
    TEST_ASSERT_EQUAL_UINT8(5u, dWrap.fired);
    TEST_ASSERT_EQUAL_UINT8(2u, dWrap.skipped);
    TEST_ASSERT_EQUAL_UINT8(5u, dWrap.busy);

    // Saturation > 255.
    CounterDelta dSat = tracker.update({300u, 2u, 0xFFFFFFF5u});
    TEST_ASSERT_TRUE(dSat.valid);
    TEST_ASSERT_TRUE(dSat.saturated);
    TEST_ASSERT_EQUAL_UINT8(255u, dSat.fired);
    TEST_ASSERT_EQUAL_UINT8(1u, dSat.skipped);
    TEST_ASSERT_EQUAL_UINT8(0u, dSat.busy);
}

static void test_capture_window_preroll_tail_ce1_and_fault_edge() {
    CaptureWindow win;
    // Feed 40 idle records: pre-roll holds only the last 32 (seq 9..40).
    for (uint32_t i = 1; i <= 40; ++i) {
        win.onRecord(makeIdleRecord(i, i * 20000u), 3u);
    }
    TEST_ASSERT_FALSE(win.isActive());
    TEST_ASSERT_EQUAL_UINT(kPreRollCapacity, win.preRollCount());
    TEST_ASSERT_EQUAL_UINT(0u, win.pendingRecords());

    // Trigger active record at seq 41 (t = 820000 us).
    ControlRecordV2 act = makeIdleRecord(41u, 41u * 20000u);
    act.mode = 1u;
    act.duty = 25u;
    win.onRecord(act, 3u);
    TEST_ASSERT_TRUE(win.isActive());
    TEST_ASSERT_EQUAL_UINT(kPreRollCapacity + 1u, win.pendingRecords());

    // Drain all 33 records and check first seq is 9, last seq is 41.
    ControlRecordV2 batch[kMaxBatchRecords];
    uint32_t expectedSeq = 9u;
    while (true) {
        const size_t n = win.takeBatch(batch, kMaxBatchRecords, true);
        if (n == 0)
            break;
        for (size_t i = 0; i < n; ++i) {
            TEST_ASSERT_EQUAL_UINT32(expectedSeq++, batch[i].seq);
        }
    }
    TEST_ASSERT_EQUAL_UINT32(42u, expectedSeq);

    // Feed quiet records for 1.98 s -> still active.
    uint32_t seq = 42u;
    uint32_t t = 41u * 20000u;
    for (int i = 0; i < 99; ++i) {
        t += 20000u;
        win.onRecord(makeIdleRecord(seq++, t), 3u);
        while (win.takeBatch(batch, kMaxBatchRecords, true) > 0) {
        }
    }
    TEST_ASSERT_TRUE(win.isActive());
    TEST_ASSERT_EQUAL_UINT8(0u, win.pendingEndFrames());

    // Next quiet record hits 2.00 s -> closes window and queues 2 @CE1 frames.
    t += 20000u;
    const uint32_t finalSeq = seq++;
    win.onRecord(makeIdleRecord(finalSeq, t), 3u);
    TEST_ASSERT_FALSE(win.isActive());
    TEST_ASSERT_EQUAL_UINT8(2u, win.pendingEndFrames());

    // End frames cannot be taken until remaining data record is drained.
    WindowEndInfo endInfo{};
    TEST_ASSERT_FALSE(win.takeEndFrame(endInfo, 1u, 2u, 25u));
    TEST_ASSERT_EQUAL_UINT(1u, win.takeBatch(batch, kMaxBatchRecords, true));
    TEST_ASSERT_EQUAL_UINT32(finalSeq, batch[0].seq);

    // Simulate sink failure on the final data batch (+1 drop -> sinkDrop=3):
    // first @CE1 must reflect sinkDrop=3.
    uint32_t sinkDrops = 3u;
    TEST_ASSERT_TRUE(win.takeEndFrame(endInfo, 1u, sinkDrops, 25u));
    TEST_ASSERT_EQUAL_UINT32(3u, endInfo.bootId);
    TEST_ASSERT_EQUAL_UINT32(9u, endInfo.firstSeq);
    TEST_ASSERT_EQUAL_UINT32(finalSeq, endInfo.lastSeq);
    TEST_ASSERT_EQUAL_UINT32(1u, endInfo.lostTotal);
    TEST_ASSERT_EQUAL_UINT32(3u, endInfo.sinkDropTotal);
    TEST_ASSERT_EQUAL_UINT32(25u, endInfo.ringHighWater);

    // Simulate sink failure on the first @CE1 (+1 drop -> sinkDrop=4):
    // second @CE1 must reflect sinkDrop=4 (and updated lostTotal/highWater if any).
    ++sinkDrops;
    TEST_ASSERT_TRUE(win.takeEndFrame(endInfo, 2u, sinkDrops, 26u));
    TEST_ASSERT_EQUAL_UINT32(2u, endInfo.lostTotal);
    TEST_ASSERT_EQUAL_UINT32(4u, endInfo.sinkDropTotal);
    TEST_ASSERT_EQUAL_UINT32(26u, endInfo.ringHighWater);
    TEST_ASSERT_FALSE(win.takeEndFrame(endInfo, 2u, sinkDrops, 26u));

    // Steady fault triggers once on rising edge, then closes after 2s quiet and does NOT re-trigger while fault stays active.
    t += 20000u;
    win.onRecord(makeIdleRecord(seq++, t, FLAG_FAULT_ACTIVE), 3u);
    TEST_ASSERT_TRUE(win.isActive());
    while (win.takeBatch(batch, kMaxBatchRecords, true) > 0) {
    }
    for (int i = 0; i < 100; ++i) {
        t += 20000u;
        win.onRecord(makeIdleRecord(seq++, t, FLAG_FAULT_ACTIVE), 3u);
        while (win.takeBatch(batch, kMaxBatchRecords, true) > 0) {
        }
    }
    TEST_ASSERT_FALSE(win.isActive());
    while (win.takeEndFrame(endInfo, 2u, sinkDrops, 26u)) {
    }
    // Further steady fault records must keep window IDLE.
    for (int i = 0; i < 10; ++i) {
        t += 20000u;
        win.onRecord(makeIdleRecord(seq++, t, FLAG_FAULT_ACTIVE), 3u);
        TEST_ASSERT_FALSE(win.isActive());
    }
}

static void test_timing_histogram_percentiles_and_overflow() {
    TimingHistogram h;
    h.reset(0);

    // First cycle establishes baseline, not counted.
    int64_t t = 1000000LL;
    h.observe(t, 0, 17000u);
    TEST_ASSERT_EQUAL_UINT32(0u, h.count());

    // 98 samples at 17000 us, 1 at 19500 us (late: > 17000+2000), 1 at 45000 us (overflow + late).
    for (int i = 0; i < 98; ++i) {
        const int64_t prev = t;
        t += 17000LL;
        h.observe(t, prev, 17000u);
    }
    {
        const int64_t prev = t;
        t += 19500LL;
        h.observe(t, prev, 17000u);
    }
    {
        const int64_t prev = t;
        t += 45000LL;
        h.observe(t, prev, 17000u);
    }

    const TimingHistogram::Summary s = h.summary();
    TEST_ASSERT_EQUAL_UINT32(100u, s.count);
    TEST_ASSERT_EQUAL_UINT32(17000u, s.p50Us);
    TEST_ASSERT_EQUAL_UINT32(19500u, s.p99Us);
    TEST_ASSERT_EQUAL_UINT32(45000u, s.maxUs);
    TEST_ASSERT_EQUAL_UINT32(2u, s.lateCount);
    TEST_ASSERT_EQUAL_UINT32(1u, s.overflowCount);
    TEST_ASSERT_FALSE(h.shouldReport(t));
    TEST_ASSERT_TRUE(h.shouldReport(1000000LL + TimingHistogram::kReportPeriodUs));

    h.reset(t);
    TEST_ASSERT_EQUAL_UINT32(0u, h.count());
}

void setUp(void) {}
void tearDown(void) {}

int main(int argc, char **argv) {
    UNITY_BEGIN();
    RUN_TEST(test_record_layout_and_roundtrip);
    RUN_TEST(test_crc32_known_vector);
    RUN_TEST(test_base64_known_vectors);
    RUN_TEST(test_golden_c2_and_ce1_frames);
    RUN_TEST(test_ring_empty_full_wrap_and_loss);
    RUN_TEST(test_counter_tracker_report_reset_wrap_first_saturation);
    RUN_TEST(test_capture_window_preroll_tail_ce1_and_fault_edge);
    RUN_TEST(test_timing_histogram_percentiles_and_overflow);
    return UNITY_END();
}
