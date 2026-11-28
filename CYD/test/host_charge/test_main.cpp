// Host test for the no-charge watch: `make test`.
#include <assert.h>
#include <stdio.h>
#include "../../src/charge_watch_core.h"

static const uint32_t T0 = 1800000000u;
static const uint32_t H = 3600;

int main() {
    // First reading ever: the count starts now, no alert.
    ChargeState s = {};
    assert(chargeAlertHours(s, T0) == 0);
    chargeUpdate(s, 60, T0);
    assert(s.lastChargeEpoch == T0 && s.floorSoc == 60);

    // Discharging only: silent just under 24 h, alerts from 24 h on.
    chargeUpdate(s, 50, T0 + 10 * H);
    assert(chargeAlertHours(s, T0 + 24 * H - 1) == 0);
    assert(chargeAlertHours(s, T0 + 24 * H) == 24);
    assert(chargeAlertHours(s, T0 + 26 * H + 1800) == 26);

    // A weak trickle below the threshold does not reset the count...
    chargeUpdate(s, 52.9f, T0 + 27 * H);
    assert(chargeAlertHours(s, T0 + 27 * H) == 27);
    // ...measured from the lowest point, not from the previous reading.
    chargeUpdate(s, 53, T0 + 28 * H);
    assert(s.lastChargeEpoch == T0 + 28 * H && s.floorSoc == 53);
    assert(chargeAlertHours(s, T0 + 28 * H) == 0);

    // A full battery cannot rise any further; it counts as charged.
    ChargeState full = {};
    chargeUpdate(full, 100, T0);
    chargeUpdate(full, 99, T0 + 30 * H);
    assert(chargeAlertHours(full, T0 + 30 * H) == 0);

    // A clock behind the stored time must not wrap into a huge age.
    assert(chargeAlertHours(s, T0) == 0);

    puts("charge watch: OK");
    return 0;
}
