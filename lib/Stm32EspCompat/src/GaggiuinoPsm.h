#pragma once
#include "GaggiuinoPsmState.h"
#include "GaggiuinoSafety.h"

// Zero-cross and gate diagnostics exist only in builds that log (controller-gaggiuino-dev).
#if GM_LOG_LEVEL > 0
#define GM_PSM_DIAG 1
#else
#define GM_PSM_DIAG 0
#endif

class GaggiuinoPsm {
  public:
    void begin();
    // Only the command receiver may authorize a new demand.
    bool authorize();
    void set(unsigned duty); // 0..GaggiuinoPsmState::FULL
    void stop();
    void poll();
    // Logs and resets the diagnostic counters. Call from a task, at most about once a second.
    void report();
#if GM_PSM_DIAG && GM_CONTROL_LOG
    struct TraceCounters {
        uint32_t fired;
        uint32_t skipped;
        uint32_t busy;
    };
    struct TraceOutput {
        uint8_t duty; // whole percent
        bool qualified;
        bool authorized;
    };
    // Caller must hold coffee::Guard.
    TraceCounters traceCountersLocked() const;
    TraceOutput traceOutputLocked() const;
#endif

  private:
    enum Loss : uint8_t { NoLoss, NoCapture, Overcapture, LateIsr, OffNominal, NoEdges, LateFire };
    void edge();
    void loseCadence(Loss reason);
    static GaggiuinoPsm *instance;
    static void interrupt();
    uint32_t previous = 0, period = 0, qualifiedEdges = 0, token = 0;
    unsigned duty = 0, divider = 1;
    GaggiuinoPsmState state{};
    bool previousValid = false, measuring = true, qualified = false, authorized = false;
#if GM_PSM_DIAG
    // Written by the zero-cross ISR, read and reset by report() under coffee::Guard.
    struct Stats {
        uint32_t edges, early, ringing, losses, fired, skipped, busy;
        uint32_t dtMin, dtMax, latencyMax;
        Loss lastLoss;
    } stats{};
    unsigned qualifiedCps = 0;
#if GM_PSM_DIAG && GM_CONTROL_LOG
    TraceCounters reportedBase{};
#endif
#endif
};
