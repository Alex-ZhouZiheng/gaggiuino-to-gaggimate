#pragma once

struct GaggiuinoPsmState {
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
            fire = residue >= 100;
            if (fire)
                residue -= 100;
        }
        phase = (phase + 1) % divider;
        return fire;
    }
};
