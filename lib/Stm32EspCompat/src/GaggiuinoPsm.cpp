#include "GaggiuinoPsm.h"

#if GM_PSM_DIAG
#define DIAG(stmt) \
    do {           \
        stmt;      \
    } while (0)
#else
#define DIAG(stmt) \
    do {           \
    } while (0)
#endif

GaggiuinoPsm *GaggiuinoPsm::instance = nullptr;

void GaggiuinoPsm::begin() {
    {
        coffee::Guard lock;
        coffee::gateOff();
        __HAL_RCC_TIM2_CLK_ENABLE();
        DBGMCU->APB1FZR1 &= ~DBGMCU_APB1FZR1_DBG_TIM2_STOP;
        __HAL_RCC_TIM2_FORCE_RESET();
        __HAL_RCC_TIM2_RELEASE_RESET();
        uint32_t clock = HAL_RCC_GetPCLK1Freq();
        if (RCC->CFGR2 & RCC_CFGR2_PPRE1_2)
            clock *= 2;
        if (clock < 1000000 || clock % 1000000)
            return;
        TIM2->PSC = clock / 1000000 - 1;
        TIM2->CR1 = TIM_CR1_OPM;
        TIM2->CCMR1 = TIM_CCMR1_OC2M_0 | TIM_CCMR1_OC2M_1 | TIM_CCMR1_OC2M_2; // PWM2
        TIM2->CCR2 = 1;
        TIM2->ARR = 6000;
        TIM2->EGR = TIM_EGR_UG;
        TIM2->SR = 0;
        MODIFY_REG(GPIOA->AFR[0], 15u << 4, GPIO_AF1_TIM2 << 4);
        MODIFY_REG(GPIOA->PUPDR, 3u << 2, 2u << 2);
        // TIM5_CH1 captures PA0 in hardware even while EXTI service is delayed.
        __HAL_RCC_TIM5_CLK_ENABLE();
        __HAL_RCC_TIM5_FORCE_RESET();
        __HAL_RCC_TIM5_RELEASE_RESET();
        TIM5->PSC = clock / 1000000 - 1;
        TIM5->ARR = UINT32_MAX;
        TIM5->CCMR1 = TIM_CCMR1_CC1S_0;
        TIM5->CCER = TIM_CCER_CC1P | TIM_CCER_CC1E;
        TIM5->EGR = TIM_EGR_UG;
        TIM5->CR1 = TIM_CR1_CEN;
        pinMode(coffee::zeroPin, INPUT_PULLUP);
        instance = this;
        attachInterrupt(digitalPinToInterrupt(coffee::zeroPin), interrupt, FALLING);
        MODIFY_REG(GPIOA->AFR[0], 15u, GPIO_AF2_TIM5);
        MODIFY_REG(GPIOA->MODER, 3u, 2u);
        TIM5->SR = 0;
        NVIC_SetPriority(EXTI0_IRQn, 4);
        EXTI->FPR1 = 1;
        NVIC_ClearPendingIRQ(EXTI0_IRQn);
    }
    delay(1000);
    coffee::Guard lock;
    measuring = false;
}
void GaggiuinoPsm::interrupt() { instance->edge(); }

void GaggiuinoPsm::stop() {
    coffee::Guard lock;
    duty = 0;
    authorized = false;
    state.clear();
    coffee::gateOff();
}
void GaggiuinoPsm::loseCadence(Loss reason) {
    DIAG(++stats.losses; stats.lastLoss = reason);
#if !GM_PSM_DIAG
    (void)reason;
#endif
    if (authorized && token == coffee::generation[coffee::Pump])
        ++coffee::generation[coffee::Pump];
    stop();
    qualified = previousValid = false;
    qualifiedEdges = period = 0;
}
void GaggiuinoPsm::poll() {
    coffee::Guard lock;
    if (previousValid && TIM5->CNT - previous > (period ? period * 13 / 10 : 22000))
        loseCadence(NoEdges);
}
bool GaggiuinoPsm::authorize() {
    coffee::Guard lock;
    poll();
    authorized = !measuring && qualified && !coffee::faults;
    token = coffee::generation[coffee::Pump];
    return authorized;
}
void GaggiuinoPsm::set(unsigned value) {
    coffee::Guard lock;
    if (!authorized || coffee::faults || token != coffee::generation[coffee::Pump] || value > GaggiuinoPsmState::FULL) {
        stop();
        return;
    }
    duty = value;
    if (!value) {
        state.clear();
        coffee::gateOff();
    }
}
void GaggiuinoPsm::edge() {
    const uint32_t status = TIM5->SR;
    const uint32_t now = TIM5->CCR1;
    const uint32_t latency = TIM5->CNT - now;
    // A second capture can land between the status and CCR reads.
    const bool captured = status & TIM_SR_CC1IF, overcaptured = (status | TIM5->SR) & TIM_SR_CC1OF;
    if (!captured || overcaptured || latency > 250) {
        TIM5->SR = ~TIM_SR_CC1OF;
        loseCadence(!captured ? NoCapture : overcaptured ? Overcapture : LateIsr);
        return;
    }
    DIAG(if (latency > stats.latencyMax) stats.latencyMax = latency);
    uint32_t dt = now - previous;
    if (previousValid && (dt < 6000 || (period && dt < period * 7 / 10))) {
        DIAG(++stats.early);
        return;
    }
    if (previousValid) {
        unsigned candidate = 0;
        for (unsigned nominal : {50u, 60u, 100u, 120u}) {
            unsigned t = 1000000 / nominal;
            if (dt >= t * 95 / 100 && dt <= t * 105 / 100)
                candidate = nominal;
        }
        if (!candidate || (period && period != 1000000 / candidate)) {
            if (period && dt < period * 95 / 100) {
                DIAG(++stats.ringing);
                return; // early ringing: retain good reference
            }
            loseCadence(OffNominal);
        } else {
            period = 1000000 / candidate;
            DIAG(if (!stats.dtMin || dt < stats.dtMin) stats.dtMin = dt; if (dt > stats.dtMax) stats.dtMax = dt);
            if (!qualified && ++qualifiedEdges >= 12) {
                unsigned cps = (1000000 + dt / 2) / dt;
                divider = cps > 80 ? 2 : 1;
                TIM2->ARR = (cps <= 55 || (cps > 80 && cps <= 110)) ? 6000 : 5000;
                qualified = true;
                DIAG(qualifiedCps = cps);
            }
        }
    }
    previousValid = true;
    previous = now;
    DIAG(++stats.edges);
    if (measuring || !qualified || !authorized || !duty || coffee::faults || token != coffee::generation[coffee::Pump])
        return;
    const bool fire = state.advance(duty, divider);
    if (!fire)
        DIAG(++stats.skipped);
    else if (TIM2->CR1 & TIM_CR1_CEN)
        DIAG(++stats.busy); // previous pulse still running: never extended, so this half wave is not fired
    if (fire && !(TIM2->CR1 & TIM_CR1_CEN)) {
        coffee::Guard lock;
        if (TIM5->CNT - now > 250) {
            loseCadence(LateFire);
            return;
        }
        TIM2->CCER = TIM_CCER_CC2E;
        MODIFY_REG(GPIOA->MODER, 3u << 2, 2u << 2);
        TIM2->CR1 |= TIM_CR1_CEN; // invariant-ok: mains-write-guard faults and generation are checked at the top of this ISR, before the Guard
        DIAG(++stats.fired);
    }
    // UNVERIFIED: qualify EXTI service latency, PA0 phase and pulse width on this board with isolated loads.
}

void GaggiuinoPsm::report() {
#if GM_PSM_DIAG
    Stats snapshot;
    unsigned cps, div, width, currentDuty;
    bool isQualified, isAuthorized;
    {
        coffee::Guard lock;
        snapshot = stats;
#if GM_PSM_DIAG && GM_CONTROL_LOG
        reportedBase.fired += snapshot.fired;
        reportedBase.skipped += snapshot.skipped;
        reportedBase.busy += snapshot.busy;
#endif
        stats = {};
        cps = qualifiedCps;
        div = divider;
        width = TIM2->ARR;
        currentDuty = GaggiuinoPsmState::toPercent(duty);
        isQualified = qualified;
        isAuthorized = authorized && token == coffee::generation[coffee::Pump];
    }
    static const char *const lossNames[] = {"none", "no-capture", "overcapture", "late-isr", "off-nominal", "no-edges",
                                            "late-fire"};
    ESP_LOGI("PSM", "ZC edges=%lu period=%lu..%lu us isr-latency-max=%lu us early=%lu ringing=%lu lost=%lu (last %s)",
             (unsigned long)snapshot.edges, (unsigned long)snapshot.dtMin, (unsigned long)snapshot.dtMax,
             (unsigned long)snapshot.latencyMax, (unsigned long)snapshot.early, (unsigned long)snapshot.ringing,
             (unsigned long)snapshot.losses, lossNames[snapshot.lastLoss]);
    ESP_LOGI("PSM", "gate qualified=%d cps=%u divider=%u width=%u us duty=%u authorized=%d fired=%lu skipped=%lu busy=%lu",
             isQualified, cps, div, width, currentDuty, isAuthorized, (unsigned long)snapshot.fired,
             (unsigned long)snapshot.skipped, (unsigned long)snapshot.busy);
#endif
}

#if GM_PSM_DIAG && GM_CONTROL_LOG
GaggiuinoPsm::TraceCounters GaggiuinoPsm::traceCountersLocked() const {
    return {reportedBase.fired + stats.fired, reportedBase.skipped + stats.skipped, reportedBase.busy + stats.busy};
}

GaggiuinoPsm::TraceOutput GaggiuinoPsm::traceOutputLocked() const {
    const uint8_t percent = static_cast<uint8_t>(GaggiuinoPsmState::toPercent(duty));
    return {percent, qualified, authorized && token == coffee::generation[coffee::Pump]};
}
#endif
