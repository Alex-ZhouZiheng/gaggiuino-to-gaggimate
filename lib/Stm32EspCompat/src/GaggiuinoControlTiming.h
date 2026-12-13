#pragma once

#include <cstdint>
#include <cstring>

namespace coffee::control_timing {

// Fixed 0..40 ms histogram at 0.1 ms (100 us) bucket width for control-loop interval statistics.
// Maintained directly by the pump task; logged every 10 s via ESP_LOGI and reset.
class TimingHistogram {
  public:
    static constexpr uint32_t kBucketWidthUs = 100u;
    static constexpr uint32_t kNumBuckets = 400u; // 0 .. 39,999 us
    static constexpr uint32_t kMaxBucketedUs = kNumBuckets * kBucketWidthUs;
    static constexpr uint32_t kLateMarginUs = 2000u;
    static constexpr int64_t kReportPeriodUs = 10000000LL;

    struct Summary {
        uint32_t count = 0;
        uint32_t p50Us = 0;
        uint32_t p99Us = 0;
        uint32_t maxUs = 0;
        uint32_t lateCount = 0;
        uint32_t overflowCount = 0;
    };

    void reset(int64_t nowUs = 0) {
        std::memset(_buckets, 0, sizeof(_buckets));
        _count = 0;
        _overflowCount = 0;
        _maxUs = 0;
        _lateCount = 0;
        _windowStartUs = nowUs;
    }

    // Record one cycle interval. First cycle (prevUs == 0) initializes windowStartUs and is not sampled.
    void observe(int64_t nowUs, int64_t prevUs, uint32_t plannedIntervalUs) {
        if (_windowStartUs == 0)
            _windowStartUs = nowUs;
        if (prevUs == 0 || nowUs < prevUs)
            return;
        const uint64_t diff = static_cast<uint64_t>(nowUs - prevUs);
        const uint32_t dtUs = diff > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(diff);
        ++_count;
        if (dtUs > _maxUs)
            _maxUs = dtUs;
        if (dtUs > plannedIntervalUs + kLateMarginUs)
            ++_lateCount;
        const uint32_t bucket = dtUs / kBucketWidthUs;
        if (bucket < kNumBuckets) {
            if (_buckets[bucket] < UINT16_MAX)
                ++_buckets[bucket];
        } else {
            ++_overflowCount;
        }
    }

    bool shouldReport(int64_t nowUs) const {
        return _windowStartUs != 0 && _count > 0 && (nowUs - _windowStartUs) >= kReportPeriodUs;
    }

    uint32_t percentileUs(uint32_t pct) const {
        if (_count == 0)
            return 0;
        if (pct > 100u)
            pct = 100u;
        // Nearest-rank index: ceil(pct * count / 100), 1-based.
        const uint64_t rank = (static_cast<uint64_t>(_count) * pct + 99u) / 100u;
        uint64_t acc = 0;
        for (uint32_t i = 0; i < kNumBuckets; ++i) {
            acc += _buckets[i];
            if (acc >= rank)
                return i * kBucketWidthUs;
        }
        return kMaxBucketedUs;
    }

    Summary summary() const {
        Summary s{};
        s.count = _count;
        s.p50Us = percentileUs(50);
        s.p99Us = percentileUs(99);
        s.maxUs = _maxUs;
        s.lateCount = _lateCount;
        s.overflowCount = _overflowCount;
        return s;
    }

    uint32_t count() const { return _count; }
    uint32_t overflowCount() const { return _overflowCount; }

  private:
    uint16_t _buckets[kNumBuckets]{};
    uint32_t _count = 0;
    uint32_t _overflowCount = 0;
    uint32_t _maxUs = 0;
    uint32_t _lateCount = 0;
    int64_t _windowStartUs = 0;
};

} // namespace coffee::control_timing
