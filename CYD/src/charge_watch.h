#pragma once
#include <stdint.h>
#include "charge_watch_core.h"

// No-charge watch with its state kept in NVS, so that time spent rebooting or
// powered off still counts.

void chargeWatchBegin();

// Feeds a successful battery reading. Only call with a synced clock.
void chargeWatchUpdate(float soc, uint32_t nowEpoch);

// Whole hours without a charge once the alert is due, otherwise 0.
uint32_t chargeWatchAlertHours(uint32_t nowEpoch);
