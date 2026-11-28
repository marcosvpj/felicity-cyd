#include "charge_watch.h"
#include <Arduino.h>
#include <Preferences.h>

static const char* NVS_NAMESPACE = "charge";
static const char* NVS_KEY_STATE = "state";
// Bounds flash wear; a reboot loses at most this much progress.
static const uint32_t SAVE_INTERVAL_MS = 60UL * 60 * 1000;

static ChargeState state = {};
static ChargeState saved = {};
static uint32_t    lastSaveMs = 0;
static bool        savedThisBoot = false;

void chargeWatchBegin() {
    Preferences prefs;
    // Read-write so that the namespace is created on first use.
    if (prefs.begin(NVS_NAMESPACE, false) &&
        prefs.getBytesLength(NVS_KEY_STATE) == sizeof(state)) {
        prefs.getBytes(NVS_KEY_STATE, &state, sizeof(state));
    }
    prefs.end();
    saved = state;
    Serial.printf("[charge] loaded lastCharge=%u floor=%.1f\n",
                  (unsigned)state.lastChargeEpoch, state.floorSoc);
}

void chargeWatchUpdate(float soc, uint32_t nowEpoch) {
    chargeUpdate(state, soc, nowEpoch);

    bool changed = state.lastChargeEpoch != saved.lastChargeEpoch ||
                   state.floorSoc != saved.floorSoc;
    if (!changed || (savedThisBoot && millis() - lastSaveMs < SAVE_INTERVAL_MS)) return;

    Preferences prefs;
    bool ok = prefs.begin(NVS_NAMESPACE, false) &&
              prefs.putBytes(NVS_KEY_STATE, &state, sizeof(state)) == sizeof(state);
    prefs.end();
    // A failed write counts toward the interval too, to avoid hammering flash.
    savedThisBoot = true;
    lastSaveMs = millis();
    if (ok) saved = state;
    Serial.printf("[charge] save %s lastCharge=%u floor=%.1f\n", ok ? "OK" : "FAILED",
                  (unsigned)state.lastChargeEpoch, state.floorSoc);
}

uint32_t chargeWatchAlertHours(uint32_t nowEpoch) {
    return chargeAlertHours(state, nowEpoch);
}
