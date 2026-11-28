// Host test for the boot log ring: `make test`.
#include <assert.h>
#include <stdio.h>
#include "../../src/bootlog_ring.h"

static void boot(BootRing& r, uint8_t reset, uint8_t stage) {
    ringStartBoot(r, reset).stage = stage;
}

int main() {
    BootRing r = {};
    boot(r, 1, STAGE_RUNNING);
    assert(r.count == 1 && r.totalBoots == 1 && r.rec[0].boot == 1);

    // A long restart loop must not evict the boots that led into it.
    boot(r, 1, STAGE_WIFI_FAILED);
    for (int i = 0; i < 1000; i++) boot(r, 3, STAGE_WIFI_FAILED);
    boot(r, 1, STAGE_RUNNING);
    assert(r.count == 4);
    assert(r.rec[0].stage == STAGE_RUNNING);
    assert(r.rec[1].resetReason == 1 && r.rec[1].repeat == 1);
    assert(r.rec[2].resetReason == 3 && r.rec[2].repeat == 1000);
    assert(r.rec[2].boot == 3);
    assert(r.rec[3].boot == 1003);

    // Distinct outcomes fill the ring and drop the oldest.
    BootRing f = {};
    for (int i = 0; i < BOOT_RING_SIZE + 3; i++) boot(f, (uint8_t)i, STAGE_RUNNING);
    assert(f.count == BOOT_RING_SIZE);
    assert(f.rec[0].boot == 4);
    assert(f.rec[BOOT_RING_SIZE - 1].boot == BOOT_RING_SIZE + 3);

    // The repeat counter saturates instead of wrapping.
    BootRing s = {};
    for (long i = 0; i < 70000; i++) boot(s, 9, STAGE_WIFI_CONNECTING);
    assert(s.rec[0].repeat == 0xFFFF);

    puts("bootlog ring: OK");
    return 0;
}
