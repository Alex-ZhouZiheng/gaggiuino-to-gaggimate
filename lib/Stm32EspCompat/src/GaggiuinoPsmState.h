#pragma once

struct GaggiuinoPsmState {
    // Duty and residue count in 0.1 % steps. Whole percents lost up to 1 % of full power, a large share of a
    // low-flow demand, and always downwards.
    static constexpr unsigned FULL = 1000;
    // `percent` must be finite and within 0..100.
    static constexpr unsigned fromPercent(float percent) { return static_cast<unsigned>(percent * (FULL / 100) + 0.5f); }
    static constexpr unsigned toPercent(unsigned duty) { return (duty + FULL / 200) / (FULL / 100); }

    unsigned residue = 0;
    unsigned phase = 0;
    bool fire = false;

    void clear() {
        residue = 0;
        phase = 0;
        fire = false;
    }

    bool advance(unsigned duty, unsigned divider) {
        if (!phase) {
            residue += duty;
            fire = residue >= FULL;
            if (fire)
                residue -= FULL;
        }
        phase = (phase + 1) % divider;
        return fire;
    }
};
