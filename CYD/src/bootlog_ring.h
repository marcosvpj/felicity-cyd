#pragma once
#include <stdint.h>
#include <string.h>

// Hardware-independent half of the boot log, kept free of Arduino headers so
// it can be unit-tested on the host (`make test`).

// How far a boot got. Stored in flash: append new values, never renumber.
enum BootStage : uint8_t {
    STAGE_STARTED = 0,
    STAGE_WIFI_CONNECTING,
    STAGE_WIFI_FAILED,
    STAGE_WIFI_OK,
    STAGE_RUNNING,      // at least one successful battery read
};

struct BootRecord {
    uint32_t boot;         // number of the first boot this record stands for
    uint32_t stageMs;      // millis() when the latest boot reached `stage`
    uint16_t repeat;       // consecutive boots that ended up identical
    uint8_t  resetReason;  // why this boot started, i.e. how the previous one ended
    uint8_t  stage;
    uint8_t  wifiStatus;
    uint8_t  discReason;   // last WiFi disconnect reason, 0 if none
};

static const uint8_t BOOT_RING_SIZE = 16;

struct BootRing {
    uint32_t   totalBoots;
    uint8_t    count;
    BootRecord rec[BOOT_RING_SIZE];  // oldest first
};

static inline bool sameOutcome(const BootRecord& a, const BootRecord& b) {
    return a.resetReason == b.resetReason && a.stage == b.stage &&
           a.wifiStatus == b.wifiStatus && a.discReason == b.discReason;
}

// Opens the record for a new boot and returns it. The previous record is
// final by now, so it is first folded into the one before it when both ended
// the same way -- otherwise a restart loop would push the boots that show how
// it began out of the ring within minutes.
static inline BootRecord& ringStartBoot(BootRing& r, uint8_t resetReason) {
    if (r.count >= 2 && sameOutcome(r.rec[r.count - 2], r.rec[r.count - 1])) {
        BootRecord& into = r.rec[r.count - 2];
        const BootRecord& last = r.rec[r.count - 1];
        uint32_t sum = (uint32_t)into.repeat + last.repeat;
        into.repeat = sum > 0xFFFF ? 0xFFFF : (uint16_t)sum;
        into.stageMs = last.stageMs;
        r.count--;
    }
    if (r.count == BOOT_RING_SIZE) {
        memmove(&r.rec[0], &r.rec[1], (BOOT_RING_SIZE - 1) * sizeof(BootRecord));
        r.count--;
    }
    BootRecord& n = r.rec[r.count++];
    n = BootRecord{};
    n.boot = ++r.totalBoots;
    n.repeat = 1;
    n.resetReason = resetReason;
    n.stage = STAGE_STARTED;
    return n;
}
