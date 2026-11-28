#include <Arduino.h>
#include <WiFi.h>
#include <TFT_eSPI.h>
#include <time.h>
#include "felicity.h"
#include "display.h"
#include "outlook.h"
#include "ota.h"
#include "bootlog.h"
#include "charge_watch.h"
#include "version.h"

// --- Config: fill in for your environment ----------------------------------
// Provide real values in include/secrets.h (gitignored) — see README.
#include "secrets.h"
static const char*    WIFI_SSID          = SECRET_WIFI_SSID;
static const char*    WIFI_PSK           = SECRET_WIFI_PSK;
static const char*    HOST               = SECRET_HOST;    // dongle on LAN
static const uint16_t PORT              = 53970;
static const uint32_t POLL_INTERVAL_MS  = 10000;           // 10 s
static const float    BATTERY_CAPACITY_AH = SECRET_BATTERY_CAPACITY_AH;
static const long     UTC_OFFSET_SEC    = SECRET_UTC_OFFSET_SEC;
static const char*    OTA_PASSWORD       = SECRET_OTA_PASSWORD;

// Forecast pull — a second, independent path that never gates the SoC path.
static const char*    OUTLOOK_URL             = SECRET_OUTLOOK_URL;
static const uint32_t OUTLOOK_POLL_INTERVAL_MS = 15UL * 60 * 1000;  // 15 min
// ---------------------------------------------------------------------------

// --- SOC history (circular buffer, sampled on its own cadence) -------------
// ~288 samples at 5 min = 24 h of sparkline history. Sampling runs on its
// own timer, decoupled from the 10 s battery poll (POLL_INTERVAL_MS) --
// otherwise the buffer would need 8640 slots to cover the same 24 h.
static const uint32_t HIST_SAMPLE_INTERVAL_MS = 5UL * 60 * 1000;  // 5 min
static const uint16_t HIST_SIZE = 288;   // 288 × 5 min = 24 h of history
static uint8_t  socHist[HIST_SIZE];
static uint16_t histHead       = 0;
static uint16_t histCount      = 0;
static uint32_t histFirstMs    = 0;
static uint32_t lastHistPushMs = 0;
static bool     histPushedOnce = false;

static void pushSoc(float soc) {
    if (histCount == 0) {
        histFirstMs = millis();
    } else if (histCount >= HIST_SIZE) {
        histFirstMs += HIST_SAMPLE_INTERVAL_MS;   // oldest slot is being overwritten
    }
    socHist[histHead] = (uint8_t)constrain((int)roundf(soc), 0, 100);
    histHead = (histHead + 1) % HIST_SIZE;
    if (histCount < HIST_SIZE) histCount++;
}

static void getTimeStr(char* buf, size_t sz) {
    struct tm ti;
    if (getLocalTime(&ti, 0)) snprintf(buf, sz, "%02d:%02d", ti.tm_hour, ti.tm_min);
    else                       snprintf(buf, sz, "--:--");
}

// Full date+time for the outlook fetch log — the point of NTP here is date
// resolution, so the log must show the date, not just HH:MM.
static void getTimestampStr(char* buf, size_t sz) {
    struct tm ti;
    if (getLocalTime(&ti, 0)) strftime(buf, sz, "%Y-%m-%dT%H:%M:%S", &ti);
    else                       snprintf(buf, sz, "unsynced");
}
// ---------------------------------------------------------------------------

static BatteryReading lastGood;
static uint32_t       lastOutlookFetchMs = 0;
static bool           outlookFetchedOnce = false;
static Outlook        cachedOutlook = {};  // last known-good forecast (survives reboot via NVS)
// Tracks whether NVS currently holds `cachedOutlook`, so a fetch that
// returns the same `fetched` timestamp doesn't skip the NVS write when the
// *previous* write silently failed (Preferences::begin() can fail) — that
// would leave the cache stale in NVS forever, undetected.
static bool           outlookCachePersisted = false;

// Resolves the cache against `today`. Cheap (<=3 strcmp), so
// called every loop tick to feed the display — not just on the 15-min
// fetch cycle — so the on-screen forecast (and the degraded state) tracks
// the calendar date rolling over, not just fetch events.
//
// Without a synced clock there is no trustworthy `today` to compare
// against, so this returns the same "nothing to show" shape as an empty
// cache (count 0, degraded) rather than risk a bogus date making every
// cached entry look like it's in the future (see resolveOutlook's caller
// contract in outlook.h).
static ResolvedForecast currentForecast(bool timeSynced, const struct tm& today) {
    if (!timeSynced) return ResolvedForecast{};
    char todayDate[11];
    strftime(todayDate, sizeof(todayDate), "%Y-%m-%d", &today);
    return resolveOutlook(cachedOutlook, todayDate, time(nullptr));
}

// Pure logging over an already-resolved forecast — callers resolve once
// per tick (currentForecast) and pass the result in here, rather than
// this function resolving again against whatever `cachedOutlook` holds
// at call time.
static void logResolvedOutlook(const ResolvedForecast& rf, const struct tm& today, const char* tag) {
    char todayDate[11];
    strftime(todayDate, sizeof(todayDate), "%Y-%m-%d", &today);
    Serial.printf("[outlook] %s today=%s degraded=%d ageSec=%u matched=%u\n",
                  tag, todayDate, rf.degraded, rf.cacheAgeSec, rf.count);
    for (uint8_t i = 0; i < rf.count; i++) {
        Serial.printf("[outlook]   +%u %s level=%s kwh_est=%.2f\n",
                      i + 1, rf.days[i].date, rf.days[i].level, rf.days[i].kwhEst);
    }
}

static bool connectWifi(uint32_t timeoutMs = 15000) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PSK);
    uint32_t start = millis();
    while (WiFi.status() != WL_CONNECTED) {
        if (millis() - start > timeoutMs) return false;
        delay(250);
    }
    return true;
}

void setup() {
    Serial.begin(115200);
    delay(200);
    Serial.println("[fw] version " FW_VERSION);

    bootLogBegin();
    displayInit();
    chargeWatchBegin();

    if (loadOutlookCache(cachedOutlook)) {
        outlookCachePersisted = true;
        Serial.printf("[outlook] loaded cache from NVS, fetched=%s days=%u\n",
                      cachedOutlook.fetched, cachedOutlook.count);
    } else {
        Serial.println("[outlook] no cache in NVS");
    }

    // The detail lines make a restart loop readable from the screen alone: a
    // reset during the WiFi attempt never reaches the failure message.
    char detail[48];
    bootLogBootLine(detail, sizeof(detail));
    displayStatus("Connecting WiFi...", TFT_WHITE, detail);
    bootLogStage(STAGE_WIFI_CONNECTING);

    if (!connectWifi()) {
        bootLogWifiLine(detail, sizeof(detail));
        displayStatus("WiFi FAILED", TFT_RED, detail);
        bootLogStage(STAGE_WIFI_FAILED);
        delay(3000);
        ESP.restart();
    }
    Serial.printf("WiFi OK, IP: %s rssi=%d\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
    bootLogStage(STAGE_WIFI_OK);

    otaInit(OTA_PASSWORD);

    configTime(UTC_OFFSET_SEC, 0, "pool.ntp.org", "time.cloudflare.com");
    displayStatus("Syncing time...", TFT_WHITE);
    // Wait up to 2 s for NTP; display will show "--:--" if it doesn't arrive
    struct tm ti;
    for (int i = 0; i < 8 && !getLocalTime(&ti, 0); i++) delay(250);
    // Boot-time proof that the cache survives a reboot: resolve it against
    // today's date as soon as we have a clock, without waiting for the
    // first fetch cycle.
    if (getLocalTime(&ti, 0)) logResolvedOutlook(currentForecast(true, ti), ti, "boot");

    displayStatus("Connecting to battery...", TFT_WHITE);
}

void loop() {
    otaHandle();

    if (WiFi.status() != WL_CONNECTED) {
        displayStatus("WiFi lost, retrying", TFT_YELLOW);
        WiFi.reconnect();
        delay(3000);
        return;
    }

    char timeStr[8];
    getTimeStr(timeStr, sizeof(timeStr));

    // Forecast pull — a separate connection from the battery TCP client,
    // so a fetch failure never corrupts or blocks SoC data. It does run
    // synchronously here before the read below, so a slow fetch can delay
    // this cycle's SoC refresh by up to TIMEOUT_MS (outlook.cpp); harmless
    // at a 15-min cadence for v0.
    //
    // Wait for NTP before the first attempt so the log's timestamp is
    // always real (dates, not "unsynced").
    struct tm nowTm;
    bool timeSynced = getLocalTime(&nowTm, 0);
    bool outlookDue = timeSynced &&
        (!outlookFetchedOnce || millis() - lastOutlookFetchMs >= OUTLOOK_POLL_INTERVAL_MS);
    if (outlookDue) {
        outlookFetchedOnce = true;
        lastOutlookFetchMs = millis();

        String outlookJson;
        char ts[24];
        getTimestampStr(ts, sizeof(ts));
        if (fetchOutlook(OUTLOOK_URL, outlookJson)) {
            Outlook parsed;
            if (parseOutlook(outlookJson, parsed)) {
                bool changed = strcmp(parsed.fetched, cachedOutlook.fetched) != 0;
                cachedOutlook = parsed;
                // Only touch NVS when the payload changed or the last write
                // didn't stick — the VPS cache means most 15-min polls
                // return the same `fetched`, and this is a device meant to
                // run for years unattended, so skip the write when possible.
                if (changed || !outlookCachePersisted) {
                    outlookCachePersisted = saveOutlookCache(outlookJson);
                }
                Serial.printf("[outlook] %s fetched OK (%s), fetched=%s days=%u nvsOk=%d\n",
                              ts, changed ? "new" : "unchanged",
                              parsed.fetched, parsed.count, outlookCachePersisted);
            } else {
                // Don't cache a malformed payload over a good one — the cache
                // must keep serving the last known-good forecast.
                Serial.printf("[outlook] %s fetch OK but parse failed, raw=%s\n",
                              ts, outlookJson.c_str());
            }
        } else {
            Serial.printf("[outlook] %s fetch failed\n", ts);
        }

    }

    // Resolved once per tick, after any cache update above, and reused for
    // both the log (only printed when a fetch was due) and the render
    // (every tick) — so the on-screen forecast also tracks the calendar
    // date rolling over to "degraded" between fetches.
    ResolvedForecast forecast = currentForecast(timeSynced, nowTm);
    if (outlookDue) logResolvedOutlook(forecast, nowTm, "resolve");

    // Without a synced clock there is no way to tell how long it has been, so
    // the watch is neither fed nor consulted.
    uint32_t nowEpoch = timeSynced ? (uint32_t)time(nullptr) : 0;

    BatteryReading r;
    if (readBattery(HOST, PORT, r)) {
        if (!lastGood.valid) bootLogStage(STAGE_RUNNING);
        if (timeSynced) chargeWatchUpdate(r.socPct, nowEpoch);
        uint32_t noChargeHours = timeSynced ? chargeWatchAlertHours(nowEpoch) : 0;
        lastGood = r;
        // History samples at its own 5 min cadence, independent of this
        // 10 s poll -- the buffer is sized for that slower rate.
        if (!histPushedOnce || millis() - lastHistPushMs >= HIST_SAMPLE_INTERVAL_MS) {
            histPushedOnce = true;
            lastHistPushMs = millis();
            pushSoc(r.socPct);
        }
        uint32_t spanSec = histCount > 0 ? (millis() - histFirstMs) / 1000 : 0;
        displayReading(r, BATTERY_CAPACITY_AH,
                       socHist, histHead, histCount, HIST_SIZE,
                       spanSec, timeStr, forecast, noChargeHours);
        Serial.printf("OK  V=%.2f I=%.1f SOC=%.1f histCount=%u rssi=%d heap=%u\n",
                      r.voltageV, r.currentA, r.socPct, histCount,
                      WiFi.RSSI(), (unsigned)ESP.getFreeHeap());
    } else {
        Serial.println("read failed");
        if (lastGood.valid) {
            uint32_t spanSec = histCount > 0 ? (millis() - histFirstMs) / 1000 : 0;
            displayReading(lastGood, BATTERY_CAPACITY_AH,
                           socHist, histHead, histCount, HIST_SIZE,
                           spanSec, timeStr, forecast,
                           timeSynced ? chargeWatchAlertHours(nowEpoch) : 0);
        } else {
            displayStatus("No data", TFT_RED);
        }
    }

    // Poll in short slices rather than one long delay() -- an OTA push
    // arriving mid-wait needs ArduinoOTA.handle() called every ~tens of ms
    // to keep up with incoming flash chunks, not just once per 10 s tick.
    uint32_t waitStart = millis();
    while (millis() - waitStart < POLL_INTERVAL_MS) {
        otaHandle();
        delay(50);
    }
}
