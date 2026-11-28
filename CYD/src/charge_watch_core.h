#pragma once
#include <stdint.h>

// Hardware-independent half of the no-charge watch (host-tested, `make test`).
//
// "Charged" means the state of charge actually went up, not merely that some
// current flowed in: a trickle on an overcast day should still raise the alert.

static const float    CHARGE_RISE_PCT    = 3.0f;   // rise above the low point
static const float    CHARGE_FULL_PCT    = 98.0f;  // full: no room left to rise
static const uint32_t CHARGE_ALERT_AFTER = 24UL * 3600;

struct ChargeState {
    uint32_t lastChargeEpoch;  // UTC seconds; 0 = nothing observed yet
    float    floorSoc;         // lowest SoC since lastChargeEpoch
};

// Feeds one battery reading. `nowEpoch` must come from a synced clock.
static inline void chargeUpdate(ChargeState& s, float soc, uint32_t nowEpoch) {
    if (s.lastChargeEpoch == 0 || soc >= CHARGE_FULL_PCT ||
        soc - s.floorSoc >= CHARGE_RISE_PCT) {
        s.lastChargeEpoch = nowEpoch;
        s.floorSoc = soc;
    } else if (soc < s.floorSoc) {
        s.floorSoc = soc;
    }
}

// Whole hours without a charge once the alert is due, otherwise 0.
static inline uint32_t chargeAlertHours(const ChargeState& s, uint32_t nowEpoch) {
    if (s.lastChargeEpoch == 0 || nowEpoch < s.lastChargeEpoch) return 0;
    uint32_t age = nowEpoch - s.lastChargeEpoch;
    return age >= CHARGE_ALERT_AFTER ? age / 3600 : 0;
}
