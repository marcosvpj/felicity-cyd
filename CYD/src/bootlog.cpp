#include "bootlog.h"
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_system.h>

static const char* NVS_NAMESPACE = "bootlog";
static const char* NVS_KEY_RING  = "ring";

static BootRing          ring = {};
static volatile uint8_t  lastDiscReason = 0;

static const char* resetName(uint8_t r) {
    switch (r) {
        case ESP_RST_POWERON:  return "POWERON";
        case ESP_RST_EXT:      return "EXT";
        case ESP_RST_SW:       return "SW";
        case ESP_RST_PANIC:    return "PANIC";
        case ESP_RST_INT_WDT:  return "INT_WDT";
        case ESP_RST_TASK_WDT: return "TASK_WDT";
        case ESP_RST_WDT:      return "WDT";
        case ESP_RST_BROWNOUT: return "BROWNOUT";
        default:               return "OTHER";
    }
}

static const char* stageName(uint8_t s) {
    static const char* names[] = {"started", "wifi-connecting", "wifi-failed",
                                  "wifi-ok", "running"};
    return s <= STAGE_RUNNING ? names[s] : "?";
}

static const char* discName(uint8_t reason) {
    return reason ? WiFi.disconnectReasonName((wifi_err_reason_t)reason) : "none";
}

static void save() {
    Preferences prefs;
    bool ok = prefs.begin(NVS_NAMESPACE, false) &&
              prefs.putBytes(NVS_KEY_RING, &ring, sizeof(ring)) == sizeof(ring);
    prefs.end();
    if (!ok) Serial.println("[boot] could not save boot log");
}

static void load() {
    Preferences prefs;
    // A missing or differently-sized blob (first boot, layout change) just
    // starts an empty log.
    if (prefs.begin(NVS_NAMESPACE, true) &&
        prefs.getBytesLength(NVS_KEY_RING) == sizeof(ring)) {
        prefs.getBytes(NVS_KEY_RING, &ring, sizeof(ring));
    }
    prefs.end();
    if (ring.count > BOOT_RING_SIZE) ring = BootRing{};
}

static void printRing() {
    Serial.println("[boot] history, oldest first:");
    for (uint8_t i = 0; i < ring.count; i++) {
        const BootRecord& b = ring.rec[i];
        Serial.printf("[boot]   #%u x%u reset=%s reached=%s at=%ums wifi=%u disc=%u(%s)\n",
                      (unsigned)b.boot, b.repeat, resetName(b.resetReason),
                      stageName(b.stage), (unsigned)b.stageMs, b.wifiStatus,
                      b.discReason, discName(b.discReason));
    }
}

void bootLogBegin() {
    load();
    ringStartBoot(ring, (uint8_t)esp_reset_reason());
    save();
    printRing();

    WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) {
        lastDiscReason = info.wifi_sta_disconnected.reason;
        Serial.printf("[wifi] disconnected at=%lums reason=%u(%s)\n",
                      millis(), lastDiscReason, discName(lastDiscReason));
    }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
}

void bootLogStage(BootStage stage) {
    if (ring.count == 0) return;
    BootRecord& b = ring.rec[ring.count - 1];
    b.stage = stage;
    b.stageMs = millis();
    // WiFi state only means something once a connection was attempted.
    b.wifiStatus = (uint8_t)WiFi.status();
    b.discReason = lastDiscReason;
    save();
    Serial.printf("[boot] stage=%s at=%ums wifi=%u disc=%u(%s) heap=%u\n",
                  stageName(stage), (unsigned)b.stageMs, b.wifiStatus,
                  b.discReason, discName(b.discReason), (unsigned)ESP.getFreeHeap());
}

void bootLogBootLine(char* buf, size_t sz) {
    snprintf(buf, sz, "boot #%u reset %s", (unsigned)ring.totalBoots,
             resetName((uint8_t)esp_reset_reason()));
}

void bootLogWifiLine(char* buf, size_t sz) {
    snprintf(buf, sz, "wifi %u: %s", (unsigned)WiFi.status(), discName(lastDiscReason));
}
