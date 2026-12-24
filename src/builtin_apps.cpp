#include "builtin_apps.h"
#include "browser.h"
#include "display.h"
#include "idf/idf_wifi.h"
#include "idf/launcher_platform.h"
#include "mykeyboard.h"
#include "py_runner.h"
#include "ui_text.h"
#include "utils.h"
#include "webInterface.h"
#include <cstdio>
#include <cstring>
#include <globals.h>
#include <sys/time.h>
#include <time.h>

namespace {

struct AppBtn {
    int16_t x, y, w, h;
    const char *label;
    uint16_t color;
};

int hitBtn(const AppBtn *btns, int count, int16_t tx, int16_t ty) {
    for (int i = 0; i < count; ++i) {
        if (tx >= btns[i].x && tx < btns[i].x + btns[i].w && ty >= btns[i].y && ty < btns[i].y + btns[i].h) {
            return i;
        }
    }
    return -1;
}

void beginAppScreen(const char *title, int x, int y) {
    tft->fillScreen(BGCOLOR);
    drawDeviceBorder();
    TouchFooter();
    tft->setTextSize(_fm);
    tft->setTextColor(ALCOLOR, BGCOLOR);
    tft->drawString(title, x, y);
}

// Returns button index activated, -2 for Exit/Esc, -1 for none
__attribute__((noinline)) int
pollAppBtn(const AppBtn *btns, int n, int &focus, unsigned long &lastTapMs, bool grid4) {
    bool up = false;
    int act = -1;
    if (touchPoint.pressed) {
        if (launcherMillis() - lastTapMs > 180) {
            act = hitBtn(btns, n, touchPoint.x, touchPoint.y);
            lastTapMs = launcherMillis();
        }
        resetGlobals();
    } else if (check(EscPress) || check(webEscPress)) {
        return -2;
    } else if (check(PrevPress) || (!grid4 && check(UpPress))) {
        focus = (focus + n - 1) % n;
    } else if (check(NextPress) || (!grid4 && check(DownPress))) {
        focus = (focus + 1) % n;
    } else if (grid4 && ((up = check(UpPress)) || check(DownPress))) {
        if (focus == n - 1) focus = 3;
        else if (up ? (focus < 4) : (focus >= 16)) focus = n - 1;
        else focus += up ? -4 : 4;
    } else if (check(SelPress)) {
        act = focus;
    }
    return act;
}

void drawBtn(const AppBtn &b, bool focused) {
    uint16_t fill = focused ? b.color : BGCOLOR;
    uint16_t txt = focused ? BGCOLOR : b.color;
    tft->fillRoundRect(b.x, b.y, b.w, b.h, 6, fill);
    tft->drawRoundRect(b.x, b.y, b.w, b.h, 6, b.color);
    tft->setTextSize(_fp);
    tft->setTextColor(txt, fill);
    tft->drawCentreString(b.label, b.x + b.w / 2, b.y + (b.h - LH * _fp) / 2, 1);
}

void adjustClockSeconds(long deltaSec) {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    tv.tv_sec += deltaSec;
    if (tv.tv_sec < 0) tv.tv_sec = 0;
    settimeofday(&tv, nullptr);
}

float parseCalcFloat(const char *s) {
    bool neg = (*s == '-');
    if (neg) ++s;
    float v = 0.0f;
    while (*s >= '0' && *s <= '9') v = v * 10.0f + (*s++ - '0');
    if (*s == '.') {
        ++s;
        float sc = 0.1f;
        while (*s >= '0' && *s <= '9') {
            v += (*s++ - '0') * sc;
            sc *= 0.1f;
        }
    }
    return neg ? -v : v;
}

void formatDoubleTrim(float v, char *out, size_t outSize) {
    if (v != v || v > 1e9f || v < -1e9f) {
        strncpy(out, "Err", outSize);
        out[outSize - 1] = '\0';
        return;
    }
    bool neg = v < 0.0f;
    if (neg) v = -v;
    if (v < 1e-5f) {
        out[0] = '0';
        out[1] = '\0';
        return;
    }
    unsigned long scaled = static_cast<unsigned long>(v * 10000.0f + 0.5f);
    unsigned long ip = scaled / 10000UL;
    unsigned long fp = scaled % 10000UL;
    char fbuf[6] = "";
    if (fp != 0) {
        fbuf[0] = '.';
        for (int i = 4; i >= 1; --i) {
            fbuf[i] = static_cast<char>('0' + (fp % 10UL));
            fp /= 10UL;
        }
        int flen = 5;
        while (flen > 1 && fbuf[flen - 1] == '0') --flen;
        fbuf[flen] = '\0';
    }
    snprintf(out, outSize, "%s%lu%s", neg ? "-" : "", ip, fbuf);
}

} // namespace

void runClockApp() {
    static int tzHours = 0;
    bool swRunning = false;
    unsigned long swAccumMs = 0;
    unsigned long swStartMs = 0;
    bool ntpRequested = false;
    String statusMsg = launcherWifiIsConnected() ? "WiFi Ready (NTP)" : "Manual / Offline";

    const int W = panelWidth();
    const int H = tftHeight;
    const int pad = 8;
    const int btnH = H >= 200 ? 28 : 22;
    const int btnY = H - btnH - 4;
    const int colW = (W - pad * 2 - 20) / 6;

    // 7 buttons: Start/Pause, Reset, -1h, +1h, +1m, NTP, Back
    const int exitW = 46;
    AppBtn btns[7] = {
        {pad,                  btnY, colW,  btnH, "GO",   ALCOLOR},
        {pad + (colW + 4) * 1, btnY, colW,  btnH, "RST",  FGCOLOR},
        {pad + (colW + 4) * 2, btnY, colW,  btnH, "-1h",  FGCOLOR},
        {pad + (colW + 4) * 3, btnY, colW,  btnH, "+1h",  FGCOLOR},
        {pad + (colW + 4) * 4, btnY, colW,  btnH, "+1m",  FGCOLOR},
        {pad + (colW + 4) * 5, btnY, colW,  btnH, "NTP",  ALCOLOR},
        {W - exitW - pad,      6,    exitW, 20,   "EXIT", ALCOLOR},
    };

    auto syncNtp = [&]() {
        if (!launcherWifiIsConnected()) {
            statusMsg = ML_TEXT("Connect WiFi first", "Подключись к Wi-Fi");
            return;
        }
        configTime(static_cast<long>(tzHours) * 3600L, 0, "pool.ntp.org", "time.nist.gov");
        statusMsg = ML_TEXT("NTP sync requested...", "Запрос времени...");
        ntpRequested = true;
    };

    if (launcherWifiIsConnected()) {
        time_t now = time(nullptr);
        struct tm tmNow;
        localtime_r(&now, &tmNow);
        if (tmNow.tm_year + 1900 < 2024) syncNtp();
    }

    int focus = 0;
    int lastFocus = -1;
    time_t lastDrawnSec = -1;
    unsigned long lastSwDec = 9999999UL;
    unsigned long lastTapMs = 0;
    bool fullRedraw = true;

    resetGlobals();
    while (!returnToMenu) {
        if (shouldReboot || webPowerOffRequested) break;

        if (fullRedraw) {
            beginAppScreen(ML_TEXT("Clock", "Часы"), pad + 2, 8);
            const int cardY = 30;
            const int cardH = btnY - cardY - 6;
            tft->drawRoundRect(pad, cardY, W - pad * 2, cardH, 8, ALCOLOR);
            for (int i = 0; i < 7; ++i) drawBtn(btns[i], i == focus);
            fullRedraw = false;
            lastFocus = focus;
            lastDrawnSec = -1;
            lastSwDec = 9999999UL;
        } else if (focus != lastFocus) {
            if (lastFocus >= 0) drawBtn(btns[lastFocus], false);
            drawBtn(btns[focus], true);
            lastFocus = focus;
            tft->display(false);
        }

        time_t now = time(nullptr);
        struct tm tmNow;
        localtime_r(&now, &tmNow);
        unsigned long swMs = swAccumMs + (swRunning ? (launcherMillis() - swStartMs) : 0);
        unsigned long swDec = swMs / 100;

        if (now != lastDrawnSec || swDec != lastSwDec) {
            const int cardY = 30;
            const int cardH = btnY - cardY - 6;
            const bool compact = cardH < 90;
            if (now != lastDrawnSec) {
                lastDrawnSec = now;
                char timeBuf[16];
                snprintf(
                    timeBuf, sizeof(timeBuf), "%02d:%02d:%02d", tmNow.tm_hour, tmNow.tm_min, tmNow.tm_sec
                );
                tft->fillRect(pad + 4, cardY + 4, W - pad * 2 - 8, compact ? 42 : 76, BGCOLOR);
                tft->setTextSize(compact ? _fm : _fg);
                tft->setTextColor(FGCOLOR, BGCOLOR);
                tft->drawCentreString(timeBuf, W / 2, cardY + (compact ? 6 : 12), 1);

                char dateBuf[36];
                if (tmNow.tm_year + 1900 >= 2024) {
                    snprintf(
                        dateBuf,
                        sizeof(dateBuf),
                        "%04d-%02d-%02d  UTC%+d",
                        tmNow.tm_year + 1900,
                        tmNow.tm_mon + 1,
                        tmNow.tm_mday,
                        tzHours
                    );
                    if (ntpRequested) {
                        statusMsg = "NTP synced";
                        ntpRequested = false;
                    }
                } else {
                    snprintf(
                        dateBuf, sizeof(dateBuf), ML_TEXT("Manual Clock  UTC%+d", "Вручную UTC%+d"), tzHours
                    );
                }
                tft->setTextSize(_fp);
                tft->setTextColor(LIGHTGREY, BGCOLOR);
                tft->drawCentreString(dateBuf, W / 2, cardY + (compact ? 26 : 44), 1);
                tft->setTextColor(ALCOLOR, BGCOLOR);
                tft->drawCentreString(statusMsg, W / 2, cardY + (compact ? 36 : 58), 1);
            }

            if (swDec != lastSwDec) {
                lastSwDec = swDec;
                unsigned long totalSec = swDec / 10;
                unsigned long mins = totalSec / 60;
                unsigned long secs = totalSec % 60;
                char swBuf[24];
                snprintf(swBuf, sizeof(swBuf), "SW %02lu:%02lu.%lu", mins, secs, swDec % 10);
                int swY = cardY + cardH - (compact ? 18 : 26);
                tft->fillRect(pad + 4, swY - 2, W - pad * 2 - 8, 20, BGCOLOR);
                tft->setTextSize(_fm);
                tft->setTextColor(swRunning ? GREEN : FGCOLOR, BGCOLOR);
                tft->drawCentreString(swBuf, W / 2, swY, 1);
            }
            tft->display(false);
        }

        int act = pollAppBtn(btns, 7, focus, lastTapMs, false);
        if (act == -2 || act == 6) break;
        if (act >= 0) {
            if (act == 0) {
                if (swRunning) {
                    swAccumMs += launcherMillis() - swStartMs;
                    swRunning = false;
                } else {
                    swStartMs = launcherMillis();
                    swRunning = true;
                }
                btns[0].label = swRunning ? "II" : "GO";
                drawBtn(btns[0], focus == 0);
            } else if (act == 1) {
                swRunning = false;
                swAccumMs = 0;
                btns[0].label = "GO";
                drawBtn(btns[0], focus == 0);
            } else if (act == 2 || act == 3) {
                int d = (act == 2) ? -1 : 1;
                if (launcherWifiIsConnected() && tmNow.tm_year + 1900 >= 2024) {
                    tzHours += d;
                    if (tzHours < -12) tzHours = 14;
                    else if (tzHours > 14) tzHours = -12;
                    syncNtp();
                } else {
                    adjustClockSeconds(d * 3600L);
                }
            } else if (act == 4) {
                adjustClockSeconds(60);
            } else if (act == 5) {
                syncNtp();
            }
            lastDrawnSec = -1;
            lastSwDec = 9999999UL;
            tft->display(false);
        }

        vTaskDelay(pdMS_TO_TICKS(25));
    }
    tft->fillScreen(BGCOLOR);
}

void runCalculatorApp() {
    static const char *labels[20] = {"C", "<-", "%", "/", "7", "8", "9", "*", "4",   "5",
                                     "6", "-",  "1", "2", "3", "+", "0", ".", "+/-", "="};

    const int W = panelWidth();
    const int H = tftHeight;
    const int pad = 6;
    const int hdrH = 22;
    const int dispH = H >= 200 ? 48 : 34;
    const int gridTop = hdrH + dispH + 6;
    const int gap = 4;
    const int cols = 4;
    const int rows = 5;
    const int cellW = (W - pad * 2 - gap * (cols - 1)) / cols;
    const int cellH = (H - gridTop - gap * rows) / rows;

    AppBtn btns[21];
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            int idx = r * cols + c;
            bool isOp = (c == 3) || (r == 0);
            uint16_t color = (idx == 19 || idx == 0) ? ALCOLOR : (isOp ? ALCOLOR : FGCOLOR);
            btns[idx] = {
                static_cast<int16_t>(pad + c * (cellW + gap)),
                static_cast<int16_t>(gridTop + r * (cellH + gap)),
                static_cast<int16_t>(cellW),
                static_cast<int16_t>(cellH),
                labels[idx],
                color
            };
        }
    }
    btns[20] = {static_cast<int16_t>(W - 48 - pad), 4, 48, 18, "EXIT", ALCOLOR};

    String input = "0";
    String expr = "";
    float acc = 0.0f;
    char pendingOp = 0;
    bool freshEntry = true;

    auto applyPending = [&](float rhs) -> bool {
        float arhs = rhs < 0 ? -rhs : rhs;
        if (pendingOp == '+') acc += rhs;
        else if (pendingOp == '-') acc -= rhs;
        else if (pendingOp == '*') acc *= rhs;
        else if (pendingOp == '/') {
            if (arhs < 1e-6f) return false;
            acc /= rhs;
        } else if (pendingOp == '%') {
            if (arhs < 1e-6f) return false;
            acc = acc - static_cast<long>(acc / rhs) * rhs;
        } else {
            acc = rhs;
        }
        return true;
    };

    auto drawDisplay = [&]() {
        const int dy = hdrH + 2;
        tft->fillRoundRect(pad, dy, W - pad * 2, dispH, 6, BGCOLOR);
        tft->drawRoundRect(pad, dy, W - pad * 2, dispH, 6, ALCOLOR);
        tft->setTextSize(_fp);
        tft->setTextColor(LIGHTGREY, BGCOLOR);
        tft->drawRightString(expr, W - pad * 2, dy + 4, 1);
        tft->setTextSize(dispH >= 44 ? _fg : _fm);
        tft->setTextColor(FGCOLOR, BGCOLOR);
        tft->drawRightString(input, W - pad * 2, dy + (dispH >= 44 ? 18 : 14), 1);
    };

    beginAppScreen(ML_TEXT("Calculator", "Калькулятор"), pad + 2, 5);
    drawDisplay();
    for (int i = 0; i < 21; ++i) drawBtn(btns[i], i == 0);
    tft->display(false);

    int focus = 0;
    int lastFocus = 0;
    unsigned long lastTapMs = 0;
    resetGlobals();

    while (!returnToMenu) {
        if (shouldReboot || webPowerOffRequested) break;

        if (focus != lastFocus) {
            drawBtn(btns[lastFocus], false);
            drawBtn(btns[focus], true);
            lastFocus = focus;
            tft->display(false);
        }

        int pressed = pollAppBtn(btns, 21, focus, lastTapMs, true);
        if (pressed == -2 || pressed == 20) break;
        if (pressed >= 0) {
            if (pressed != focus) {
                drawBtn(btns[focus], false);
                focus = pressed;
                lastFocus = pressed;
                drawBtn(btns[focus], true);
            }
            const char *k = labels[pressed];
            if (k[0] == 'C') {
                input = "0";
                expr = "";
                acc = 0.0;
                pendingOp = 0;
                freshEntry = true;
            } else if (k[0] == '<') {
                if (!freshEntry && input.length() > 1) input.remove(input.length() - 1);
                else input = "0";
            } else if (k[1] == '/') {
                if (input != "0" && input != "Err") {
                    if (input.startsWith("-")) input.remove(0, 1);
                    else input = "-" + input;
                }
            } else if (k[0] == '.') {
                if (freshEntry || input == "Err") {
                    input = "0.";
                    freshEntry = false;
                } else if (input.indexOf('.') < 0) {
                    input += ".";
                }
            } else if (k[0] >= '0' && k[0] <= '9') {
                if (freshEntry || input == "0" || input == "Err") {
                    input = k;
                    freshEntry = false;
                } else if (input.length() < 12) {
                    input += k;
                }
            } else if (k[0] == '=') {
                if (pendingOp != 0) {
                    float rhs = parseCalcFloat(input.c_str());
                    char buf[24];
                    if (applyPending(rhs)) formatDoubleTrim(acc, buf, sizeof(buf));
                    else strcpy(buf, "Err");
                    input = buf;
                    expr = "";
                    pendingOp = 0;
                    freshEntry = true;
                }
            } else {
                // Binary operator: +, -, *, /, %
                float cur = parseCalcFloat(input.c_str());
                char buf[24];
                if (pendingOp != 0 && !freshEntry) {
                    if (!applyPending(cur)) {
                        input = "Err";
                        expr = "";
                        pendingOp = 0;
                        freshEntry = true;
                        drawDisplay();
                        tft->display(false);
                        continue;
                    }
                } else {
                    acc = cur;
                }
                pendingOp = k[0];
                formatDoubleTrim(acc, buf, sizeof(buf));
                input = buf;
                expr = String(buf) + " " + k;
                freshEntry = true;
            }
            drawDisplay();
            tft->display(false);
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    tft->fillScreen(BGCOLOR);
}

void appsMenu() {
    std::vector<Option> opts = {
        {ML_TEXT("Web Browser", "Браузер"), [=]() { runBrowserApp(); }},
        {ML_TEXT("Clock & Stopwatch", "Часы и секундомер"), [=]() { runClockApp(); }},
        {ML_TEXT("Calculator", "Калькулятор"), [=]() { runCalculatorApp(); }},
        {"MicroPython", [=]() { pythonMenu(); }},
        {ML_TEXT("Back", "Назад"), [=]() {}},
    };
    loopOptions(opts, false);
}
