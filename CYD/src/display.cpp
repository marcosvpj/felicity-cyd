#include "display.h"
#include "version.h"
#include <TFT_eSPI.h>
#include <Arduino.h>
#include <math.h>
#include <string.h>
#include <stdio.h>

static TFT_eSPI tft;

void displayInit() {
    tft.init();
    tft.setRotation(1);
    tft.invertDisplay(true);   // ILI9341_2_DRIVER panel needs inversion, else green/red render as purple
    tft.fillScreen(TFT_BLACK);
    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, HIGH);
}

// No custom condensed font asset yet: built-in TFT_eSPI fonts are used as
// fallback, so identity is approximate until the font is converted and
// dropped into CYD/.
static uint16_t COL_DIVIDER, COL_LABEL, COL_GOOD, COL_BAD, COL_OK;

static void initPalette() {
    static bool done = false;
    if (done) return;
    COL_DIVIDER = tft.color565(0x33, 0x33, 0x33);
    COL_LABEL   = tft.color565(0x6E, 0x6E, 0x6E);
    COL_GOOD    = tft.color565(0x00, 0xE0, 0x5A);
    COL_BAD     = tft.color565(0xFF, 0x7A, 0x18);
    COL_OK      = TFT_WHITE;
    done = true;
}

// Forecast level -> color: good=green, bad=orange, ok=neutral.
// Never derived from weathercode -- level/kwh_est is the only input.
static uint16_t levelColor(const char* level) {
    if (!strcmp(level, "good")) return COL_GOOD;
    if (!strcmp(level, "bad"))  return COL_BAD;
    return COL_OK;
}

// SoC number color by range. Red is reserved for this -- never used for a
// bad forecast, which stays orange.
static uint16_t socColor(float soc) {
    if (soc < 50) return TFT_RED;
    if (soc < 70) return TFT_YELLOW;
    return COL_GOOD;
}

static void fmtHM(char* buf, size_t sz, float hours) {
    int h = (int)hours;
    int m = (int)((hours - h) * 60);
    if (h > 0) snprintf(buf, sz, "%dh %02dm", h, m);
    else        snprintf(buf, sz, "%dm",       m);
}

// Procedural sky icons, distinct by SHAPE + color, not hue alone -- the
// ILI9341's viewing-angle shift can bring green and orange/yellow close
// together from the side.
static void drawSun(int cx, int cy, int size, uint16_t color) {
    int r = size / 3;
    tft.fillCircle(cx, cy, r, color);
    for (int a = 0; a < 8; a++) {
        float ang = a * (PI / 4.0f);
        int x1 = cx + (int)(cosf(ang) * r * 1.4f), y1 = cy + (int)(sinf(ang) * r * 1.4f);
        int x2 = cx + (int)(cosf(ang) * r * 1.9f), y2 = cy + (int)(sinf(ang) * r * 1.9f);
        tft.drawLine(x1, y1, x2, y2, color);
    }
}

static void drawCloud(int cx, int cy, int size, uint16_t color) {
    int r = size / 4;
    tft.fillCircle(cx - r,           cy,           r,                      color);
    tft.fillCircle(cx + (int)(r * 0.8f), cy - r / 2, (int)(r * 1.2f),      color);
    tft.fillCircle(cx + r * 2,       cy,           r,                      color);
    tft.fillRect(cx - r * 2, cy, r * 4, r, color);
}

// Weekday abbreviation (Portuguese, unaccented) from a "YYYY-MM-DD" date --
// Zeller's congruence, `+5*J` in place of the usual `-2*J` so every term
// stays non-negative (avoids the sign trap in C's `%` on negative operands).
static const char* weekdayAbbrev(const char* dateStr) {
    int y, m, d;
    if (sscanf(dateStr, "%d-%d-%d", &y, &m, &d) != 3) return "";
    if (m < 3) { m += 12; y -= 1; }
    int K = y % 100;
    int J = y / 100;
    int h = (d + (13 * (m + 1)) / 5 + K + K / 4 + J / 4 + 5 * J) % 7;
    static const char* names[7] = {"SAB", "DOM", "SEG", "TER", "QUA", "QUI", "SEX"};
    return names[h];
}

static void drawIcon(int cx, int cy, int size, const char* level) {
    uint16_t color = levelColor(level);
    if (!strcmp(level, "good")) {
        drawSun(cx, cy, size, color);
    } else if (!strcmp(level, "bad")) {
        drawCloud(cx, cy, size, color);
    } else {
        drawSun(cx - size / 5, cy - size / 6, (int)(size * 0.6f), color);
        drawCloud(cx + size / 6, cy + size / 8, (int)(size * 0.8f), color);
    }
}

void displayReading(const BatteryReading& r, float capacityAh,
                    const uint8_t* hist, uint16_t histHead,
                    uint16_t histCount, uint16_t histSize,
                    uint32_t histSpanSec, const char* timeStr,
                    const ResolvedForecast& outlook,
                    uint32_t noChargeHours) {
    (void)histSpanSec;  // base region title is the fixed "SoC 24h", not a
                         // dynamic span -- v0 accepts a gap post-reboot.
    initPalette();

    tft.fillScreen(TFT_BLACK);
    tft.drawFastVLine(240, 0, 168, COL_DIVIDER);
    tft.drawFastHLine(0, 168, 320, COL_DIVIDER);

    // ── Top-left: current state (0,0)-(239,167) ──
    tft.setTextColor(COL_LABEL, TFT_BLACK);
    tft.setTextDatum(TL_DATUM);
    tft.drawString("SOLAR", 8, 8, 1);
    tft.setTextDatum(TR_DATUM);
    tft.drawString(timeStr, 232, 8, 1);

    // Status pill: a one-word summary of currentA's sign next to the "SOLAR"
    // label. Kept short on purpose -- the full "vazio em Xh Ym" / "cheio em
    // Xh Ym" estimate below is too wide to fit a pill without colliding with
    // the clock.
    const char* pillWord = (r.currentA > 0.1f) ? "CARGA"
                          : (r.currentA < -0.1f) ? "DESCARGA"
                          : "OCIOSO";
    int solarW = tft.textWidth("SOLAR", 1);
    int pillX = 8 + solarW + 8;
    int pillW = tft.textWidth(pillWord, 1) + 10;
    tft.fillRoundRect(pillX, 5, pillW, 12, 3, COL_DIVIDER);
    tft.setTextColor(TFT_WHITE, COL_DIVIDER);
    tft.setTextDatum(TL_DATUM);
    tft.drawString(pillWord, pillX + 5, 7, 1);

    char numBuf[8];
    snprintf(numBuf, sizeof(numBuf), "%.0f", r.socPct);
    tft.setTextColor(socColor(r.socPct), TFT_BLACK);
    tft.setTextDatum(TL_DATUM);
    tft.drawString(numBuf, 8, 20, 7);              // font 7: 48px digits, dominant element
    int numW = tft.textWidth(numBuf, 7);
    tft.setTextDatum(BL_DATUM);
    tft.drawString("%", 8 + numW + 4, 20 + 48, 4);  // ~half height, aligned to number's base

    char estBuf[24];
    if (r.currentA < -0.1f) {
        char t[16];
        fmtHM(t, sizeof(t), (r.socPct / 100.0f) * capacityAh / -r.currentA);
        snprintf(estBuf, sizeof(estBuf), "vazio em %s", t);
    } else if (r.currentA > 0.1f) {
        char t[16];
        fmtHM(t, sizeof(t), ((100.0f - r.socPct) / 100.0f) * capacityAh / r.currentA);
        snprintf(estBuf, sizeof(estBuf), "cheio em %s", t);
    } else {
        snprintf(estBuf, sizeof(estBuf), "ocioso");
    }
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.setTextDatum(TL_DATUM);
    tft.drawString(estBuf, 8, 98, 2);

    char voltNum[8], ampNum[8], tempNum[8];
    snprintf(voltNum, sizeof(voltNum), "%.1f", r.voltageV);
    snprintf(ampNum, sizeof(ampNum), "%+.1f", r.currentA);
    snprintf(tempNum, sizeof(tempNum), "%.1f", r.tempMaxC);

    int ampX = 8 + tft.textWidth(voltNum, 4) + tft.textWidth("V", 2) + 14;
    int tempX = ampX + tft.textWidth(ampNum, 4) + tft.textWidth("A", 2) + 14;
    tft.setTextColor(COL_LABEL, TFT_BLACK);
    tft.setTextDatum(TL_DATUM);
    tft.drawString("BARRAMENTO", 8, 128, 1);
    tft.drawString("CORRENTE", ampX, 128, 1);
    tft.drawString("TEMP", tempX, 128, 1);

    int x = 8;
    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString(voltNum, x, 144, 4);
    x += tft.textWidth(voltNum, 4);
    tft.setTextColor(COL_LABEL, TFT_BLACK);
    tft.drawString("V", x, 154, 2);
    x += tft.textWidth("V", 2) + 14;
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString(ampNum, x, 144, 4);
    x += tft.textWidth(ampNum, 4);
    tft.setTextColor(COL_LABEL, TFT_BLACK);
    tft.drawString("A", x, 154, 2);
    x += tft.textWidth("A", 2) + 14;
    tft.setTextColor(TFT_WHITE, TFT_BLACK);
    tft.drawString(tempNum, x, 144, 4);
    x += tft.textWidth(tempNum, 4);
    tft.setTextColor(COL_LABEL, TFT_BLACK);
    tft.drawString("C", x, 154, 2);

    // ── Top-right: forecast (240,0)-(319,167), ~80px ──
    tft.setTextColor(COL_LABEL, TFT_BLACK);
    tft.setTextDatum(TL_DATUM);
    tft.drawString("PREVISAO kWh", 248, 8, 1);

    const int colCx = 280;
    if (outlook.count > 0) {
        const OutlookDay& tomorrow = outlook.days[0];
        drawIcon(colCx, 26, 30, tomorrow.level);

        char kwhBuf[8];
        snprintf(kwhBuf, sizeof(kwhBuf), "%.1f", tomorrow.kwhEst);
        tft.setTextColor(levelColor(tomorrow.level), TFT_BLACK);
        tft.setTextDatum(TC_DATUM);
        tft.drawString(kwhBuf, colCx, 46, 4);
        tft.setTextColor(COL_LABEL, TFT_BLACK);
        tft.drawString("AMANHA", colCx, 74, 1);

        const int mx[2] = {259, 301};
        for (uint8_t i = 1; i <= 2 && i < outlook.count; i++) {
            const OutlookDay& d = outlook.days[i];
            drawIcon(mx[i - 1], 100, 18, d.level);
            char dBuf[6];
            snprintf(dBuf, sizeof(dBuf), "%.1f", d.kwhEst);
            tft.setTextColor(levelColor(d.level), TFT_BLACK);
            tft.setTextDatum(TC_DATUM);
            tft.drawString(dBuf, mx[i - 1], 112, 2);
            tft.setTextColor(COL_LABEL, TFT_BLACK);
            tft.drawString(weekdayAbbrev(d.date), mx[i - 1], 130, 1);
        }

        char freshBuf[24];
        snprintf(freshBuf, sizeof(freshBuf), "ATUALIZ HA %uh", (unsigned)(outlook.cacheAgeSec / 3600));
        tft.setTextColor(COL_LABEL, TFT_BLACK);
        tft.setTextDatum(TR_DATUM);
        tft.drawString(freshBuf, 312, 152, 1);
    } else if (outlook.degraded) {
        // `degraded` is the authoritative signal (no cached date is still
        // in the future) -- gray "?" instead of an icon. `cacheAgeSec`
        // further distinguishes "had a cache, it went stale" from "never
        // fetched at all" (both are `degraded`, per resolveOutlook).
        tft.setTextColor(COL_LABEL, TFT_BLACK);
        tft.setTextDatum(TC_DATUM);
        tft.drawString("?", colCx, 30, 4);
        if (outlook.cacheAgeSec > 0) {
            tft.drawString("previsao", colCx, 80, 1);
            char staleBuf[16];
            snprintf(staleBuf, sizeof(staleBuf), "antiga %ud", (unsigned)(outlook.cacheAgeSec / 86400));
            tft.drawString(staleBuf, colCx, 92, 1);
        } else {
            tft.drawString("sem prev.", colCx, 80, 1);
        }
    }

    // ── Bottom: 24h chart (0,168)-(319,239) ──
    tft.setTextColor(COL_LABEL, TFT_BLACK);
    tft.setTextDatum(TL_DATUM);
    tft.drawString("SoC 24h", 8, 172, 1);

    // Fixed vertical axis, 0-100%: a floating scale (the previous vmax/vmin
    // of the window) made a shallow dip and a real emergency-level drop
    // render identically -- exactly the comparison this chart exists for.
    // FLOOR_PCT is the load-shedding threshold, marked with a dashed
    // reference line; MIN_PCT is context-only (no line -- the mockup draws
    // just the one guide) but both are named in the legend for reference.
    static const uint8_t MIN_PCT = 40;
    static const uint8_t FLOOR_PCT = 60;

    char scaleBuf[24];
    snprintf(scaleBuf, sizeof(scaleBuf), "MIN %u%% - PISO %u%%", MIN_PCT, FLOOR_PCT);
    tft.setTextDatum(TR_DATUM);
    tft.drawString(scaleBuf, 312, 172, 1);

    const int16_t GX = 8, GY = 186, GW = 304, GH = 34;

    // No-charge alert: covers the chart's title row while active. Orange, not
    // red -- red is kept for a critically low battery.
    if (noChargeHours > 0) {
        char alertBuf[32];
        snprintf(alertBuf, sizeof(alertBuf), "SEM CARGA HA %uh", (unsigned)noChargeHours);
        tft.fillRect(0, 169, 320, 16, COL_BAD);
        tft.setTextColor(TFT_BLACK, COL_BAD);
        tft.setTextDatum(TC_DATUM);
        tft.drawString(alertBuf, 160, 169, 2);
        tft.setTextColor(COL_LABEL, TFT_BLACK);
    }

    int16_t floorY = GY + GH - 1 - (int16_t)((int32_t)FLOOR_PCT * (GH - 1) / 100);
    for (int16_t sx = GX; sx < GX + GW; sx += 6) {
        tft.drawFastHLine(sx, floorY, 3, COL_LABEL);
    }

    if (histCount >= 2) {
        int16_t prevX = -1, prevY = -1;
        for (int16_t sx = 0; sx < GW; sx++) {
            uint16_t hi = (uint16_t)(((uint32_t)sx * (histCount - 1)) / (GW - 1));
            if (hi >= histCount) hi = histCount - 1;
            uint16_t idx = (uint16_t)((histHead - histCount + hi + histSize) % histSize);
            int16_t py = GY + GH - 1 - (int16_t)((int32_t)hist[idx] * (GH - 1) / 100);
            int16_t px = GX + sx;
            if (prevX >= 0) tft.drawLine(prevX, prevY, px, py, COL_GOOD);
            prevX = px;
            prevY = py;
        }
    }

    tft.setTextColor(COL_LABEL, TFT_BLACK);
    const int16_t tickY = GY + GH + 4;
    tft.setTextDatum(TL_DATUM);
    tft.drawString("-24h", GX, tickY, 1);
    tft.setTextDatum(TC_DATUM);
    tft.drawString("-12h", GX + GW / 2, tickY, 1);
    tft.setTextDatum(TR_DATUM);
    tft.drawString("AGORA", GX + GW, tickY, 1);

    // Build label, so the running firmware can be identified. Prefixed and
    // kept in the bottom strip, away from the clock: next to it, a bare date
    // reads as today's.
    tft.setTextDatum(TC_DATUM);
    tft.drawString("fw " FW_VERSION, 160, 232, 1);
}

void displayStatus(const char* msg, uint16_t color, const char* detail) {
    tft.fillScreen(TFT_BLACK);
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(color, TFT_BLACK);
    tft.drawString(msg, 160, 120, 4);
    if (detail) tft.drawString(detail, 160, 152, 2);
}
