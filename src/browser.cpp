#include "browser.h"
#include "cyrillic_font.h"
#include "display.h"
#include "idf/idf_http_client.h"
#include "idf/idf_wifi.h"
#include "mykeyboard.h"
#include "onlineLauncher.h"
#include "settings.h"
#include <JPEGDecoder.h>
#include <PNGdec.h>
#include <globals.h>
#include <map>
#include <vector>

namespace {

enum LineType { LINE_TEXT, LINE_LINK, LINE_INPUT, LINE_SUBMIT, LINE_BUTTON, LINE_IMAGE, LINE_HR };

struct BrowserLine {
    String text;
    uint16_t color;
    uint16_t bgColor;
    LineType type;
    String targetUrl;
    String jsAction;
    int inputIndex; // -1 if not input
    int formIndex;  // -1 if not form
    bool isHeader;
};

struct BrowserInput {
    String type; // "text", "search", "password", "submit", "button", "hidden"
    String name;
    String value;
    String placeholder;
    int formIndex;
};

struct BrowserForm {
    String action;
    String method; // "GET", "POST"
    std::vector<int> inputIndices;
};

// URL Encoding helper
static String urlEncode(const String &str) {
    String encoded = "";
    for (size_t i = 0; i < str.length(); i++) {
        char c = str[i];
        if (isalnum((unsigned char)c) || c == '-' || c == '_' || c == '.' || c == '~') {
            encoded += c;
        } else if (c == ' ') {
            encoded += '+';
        } else {
            char buf[4];
            snprintf(buf, sizeof(buf), "%%%02X", (unsigned char)c);
            encoded += buf;
        }
    }
    return encoded;
}

// URL Resolution helper (handles relative paths, absolute paths, query params)
static String resolveUrl(const String &base, const String &rel) {
    String r = rel;
    r.trim();
    if (r.isEmpty()) return base;
    if (r.startsWith("http://") || r.startsWith("https://") || r.startsWith("javascript:")) { return r; }
    if (r.startsWith("//")) {
        int protoIdx = base.indexOf("://");
        String proto = (protoIdx > 0) ? base.substring(0, protoIdx) : "http";
        return proto + ":" + r;
    }

    int protoIdx = base.indexOf("://");
    String proto = "http";
    String rest = base;
    if (protoIdx > 0) {
        proto = base.substring(0, protoIdx);
        rest = base.substring(protoIdx + 3);
    }
    int slashIdx = rest.indexOf('/');
    String host = (slashIdx >= 0) ? rest.substring(0, slashIdx) : rest;
    String basePath = (slashIdx >= 0) ? rest.substring(slashIdx) : "/";

    if (r.startsWith("?")) {
        int qIdx = base.indexOf('?');
        String noQuery = (qIdx >= 0) ? base.substring(0, qIdx) : base;
        return noQuery + r;
    }

    if (r.startsWith("/")) { return proto + "://" + host + r; }

    // Relative to directory of base
    int lastSlash = basePath.lastIndexOf('/');
    String dir = (lastSlash >= 0) ? basePath.substring(0, lastSlash + 1) : "/";
    return proto + "://" + host + dir + r;
}

static String getTagAttr(const String &tag, const String &attr) {
    String tagLow = tag;
    tagLow.toLowerCase();
    String search = attr;
    search.toLowerCase();
    search += "=";

    int idx = tagLow.indexOf(search);
    if (idx < 0) {
        search = attr;
        search.toLowerCase();
        search += " =";
        idx = tagLow.indexOf(search);
        if (idx < 0) return "";
    }

    int valStart = tag.indexOf('=', idx);
    if (valStart < 0) return "";
    valStart++;
    while (valStart < static_cast<int>(tag.length()) && (tag[valStart] == ' ' || tag[valStart] == '\t'))
        valStart++;
    if (valStart >= static_cast<int>(tag.length())) return "";

    char quote = tag[valStart];
    if (quote == '"' || quote == '\'') {
        valStart++;
        int valEnd = tag.indexOf(quote, valStart);
        if (valEnd < 0) valEnd = tag.length();
        return tag.substring(valStart, valEnd);
    } else {
        int valEnd = valStart;
        while (valEnd < static_cast<int>(tag.length()) && tag[valEnd] != ' ' && tag[valEnd] != '>' &&
               tag[valEnd] != '\t' && tag[valEnd] != '/') {
            valEnd++;
        }
        return tag.substring(valStart, valEnd);
    }
}

static void jsAlert(const String &msg) {
    int boxW = 260;
    int boxH = 96;
    int boxX = (tftWidth - boxW) / 2;
    int boxY = (tftHeight - boxH) / 2;
    tft->fillRoundRect(boxX, boxY, boxW, boxH, 6, BGCOLOR);
    tft->drawRoundRect(boxX, boxY, boxW, boxH, 6, ALCOLOR);
    tft->fillRoundRect(boxX + 2, boxY + 2, boxW - 4, 20, 4, ALCOLOR);
    tft->setTextColor(BGCOLOR, ALCOLOR);
    tft->setTextSize(_fp);
    tft->drawString("JavaScript Alert", boxX + 8, boxY + 6);

    tft->setTextColor(FGCOLOR, BGCOLOR);
    int lineY = boxY + 28;
    int start = 0;
    int mLen = msg.length();
    while (start < mLen && lineY < boxY + boxH - 24) {
        int take = min(36, mLen - start);
        tft->drawString(msg.substring(start, start + take), boxX + 8, lineY);
        start += take;
        lineY += 12;
    }

    tft->fillRoundRect(boxX + boxW / 2 - 25, boxY + boxH - 22, 50, 18, 3, ALCOLOR);
    tft->setTextColor(BGCOLOR, ALCOLOR);
    tft->drawString("OK", boxX + boxW / 2 - 8, boxY + boxH - 18);
    tft->display(false);

    while (true) {
        if (touchPoint.pressed) {
            touchPoint.Clear();
            break;
        }
        if (check(SelPress) || check(EscPress) || check(webEscPress)) { break; }
        vTaskDelay(pdMS_TO_TICKS(30));
    }
}

// Micro JavaScript Evaluator
static String evalJsExpr(const String &rawExpr, std::map<String, String> &vars, const String &currentUrl) {
    String expr = rawExpr;
    expr.trim();
    if (expr.isEmpty()) return "";

    if ((expr.startsWith("\"") && expr.endsWith("\"")) || (expr.startsWith("'") && expr.endsWith("'"))) {
        return expr.substring(1, expr.length() - 1);
    }

    bool isNum = true;
    for (size_t i = 0; i < expr.length(); ++i) {
        if (!isdigit(expr[i]) && expr[i] != '.' && expr[i] != '-') {
            isNum = false;
            break;
        }
    }
    if (isNum && expr.length() > 0) return expr;

    if (expr == "location.href" || expr == "window.location.href" || expr == "document.URL") {
        return currentUrl;
    }
    if (expr == "true") return "true";
    if (expr == "false") return "false";
    if (expr == "null" || expr == "undefined") return "";

    if (vars.find(expr) != vars.end()) { return vars[expr]; }

    int plusIdx = expr.indexOf('+');
    if (plusIdx > 0 && plusIdx < static_cast<int>(expr.length()) - 1) {
        String left = evalJsExpr(expr.substring(0, plusIdx), vars, currentUrl);
        String right = evalJsExpr(expr.substring(plusIdx + 1), vars, currentUrl);
        bool numL = left.length() > 0, numR = right.length() > 0;
        for (size_t i = 0; i < left.length(); i++)
            if (!isdigit(left[i]) && left[i] != '.') numL = false;
        for (size_t i = 0; i < right.length(); i++)
            if (!isdigit(right[i]) && right[i] != '.') numR = false;
        if (numL && numR) {
            double v = left.toDouble() + right.toDouble();
            if (v == static_cast<long>(v)) return String(static_cast<long>(v));
            return String(v);
        }
        return left + right;
    }

    int minusIdx = expr.indexOf('-');
    if (minusIdx > 0 && minusIdx < static_cast<int>(expr.length()) - 1) {
        String left = evalJsExpr(expr.substring(0, minusIdx), vars, currentUrl);
        String right = evalJsExpr(expr.substring(minusIdx + 1), vars, currentUrl);
        double v = left.toDouble() - right.toDouble();
        if (v == static_cast<long>(v)) return String(static_cast<long>(v));
        return String(v);
    }

    int mulIdx = expr.indexOf('*');
    if (mulIdx > 0 && mulIdx < static_cast<int>(expr.length()) - 1) {
        String left = evalJsExpr(expr.substring(0, mulIdx), vars, currentUrl);
        String right = evalJsExpr(expr.substring(mulIdx + 1), vars, currentUrl);
        double v = left.toDouble() * right.toDouble();
        if (v == static_cast<long>(v)) return String(static_cast<long>(v));
        return String(v);
    }

    return expr;
}

static bool evalJs(
    const String &script, String &currentUrl, std::vector<String> &history, std::map<String, String> &vars,
    std::map<String, String> &funcs, String &docWriteOut, bool &navigated
) {
    navigated = false;
    String code = script;
    code.replace("\r", " ");
    code.replace("\n", ";");

    int start = 0;
    while (start < static_cast<int>(code.length())) {
        int end = code.indexOf(';', start);
        if (end < 0) end = code.length();
        String stmt = code.substring(start, end);
        stmt.trim();
        start = end + 1;
        if (stmt.isEmpty() || stmt.startsWith("//")) continue;

        if (stmt.startsWith("alert(") && stmt.endsWith(")")) {
            String arg = stmt.substring(6, stmt.length() - 1);
            String val = evalJsExpr(arg, vars, currentUrl);
            jsAlert(val);
            continue;
        }

        if (stmt.startsWith("confirm(") && stmt.endsWith(")")) {
            String arg = stmt.substring(8, stmt.length() - 1);
            String val = evalJsExpr(arg, vars, currentUrl);
            jsAlert("Confirm: " + val);
            continue;
        }

        if (stmt.startsWith("prompt(") && stmt.endsWith(")")) {
            String args = stmt.substring(7, stmt.length() - 1);
            int comma = args.indexOf(',');
            String pmsg = (comma > 0) ? evalJsExpr(args.substring(0, comma), vars, currentUrl)
                                      : evalJsExpr(args, vars, currentUrl);
            String pdef = (comma > 0) ? evalJsExpr(args.substring(comma + 1), vars, currentUrl) : "";
            String res = keyboard(pdef, 80, pmsg);
            vars["lastPrompt"] = res;
            continue;
        }

        if (stmt == "history.back()" || stmt == "history.go(-1)") {
            if (!history.empty()) {
                currentUrl = history.back();
                history.pop_back();
                navigated = true;
                return true;
            }
            continue;
        }

        if (stmt.startsWith("document.write(") && stmt.endsWith(")")) {
            String arg = stmt.substring(15, stmt.length() - 1);
            String val = evalJsExpr(arg, vars, currentUrl);
            docWriteOut += val;
            continue;
        }

        if (stmt.startsWith("console.log(") && stmt.endsWith(")")) {
            String arg = stmt.substring(12, stmt.length() - 1);
            String val = evalJsExpr(arg, vars, currentUrl);
            Serial.printf("[JS Console] %s\n", val.c_str());
            continue;
        }

        if (stmt.startsWith("location.href") || stmt.startsWith("window.location") ||
            stmt.startsWith("location.replace(") || (stmt.startsWith("location") && stmt.indexOf('=') > 0)) {
            int eqIdx = stmt.indexOf('=');
            String target = "";
            if (stmt.startsWith("location.replace(") && stmt.endsWith(")")) {
                target = stmt.substring(17, stmt.length() - 1);
            } else if (eqIdx > 0) {
                target = stmt.substring(eqIdx + 1);
            }
            if (!target.isEmpty()) {
                String val = evalJsExpr(target, vars, currentUrl);
                val.trim();
                if (!val.isEmpty()) {
                    history.push_back(currentUrl);
                    currentUrl = resolveUrl(currentUrl, val);
                    navigated = true;
                    return true;
                }
            }
            continue;
        }

        if (stmt.startsWith("var ")) stmt = stmt.substring(4);
        else if (stmt.startsWith("let ")) stmt = stmt.substring(4);
        else if (stmt.startsWith("const ")) stmt = stmt.substring(6);
        stmt.trim();

        int eqIdx = stmt.indexOf('=');
        if (eqIdx > 0) {
            String varName = stmt.substring(0, eqIdx);
            varName.trim();
            String varExpr = stmt.substring(eqIdx + 1);
            varExpr.trim();
            if (varName.length() > 0) { vars[varName] = evalJsExpr(varExpr, vars, currentUrl); }
            continue;
        }

        int paren = stmt.indexOf('(');
        if (paren > 0 && stmt.endsWith(")")) {
            String fn = stmt.substring(0, paren);
            fn.trim();
            if (funcs.find(fn) != funcs.end()) {
                evalJs(funcs[fn], currentUrl, history, vars, funcs, docWriteOut, navigated);
                if (navigated) return true;
            }
        }
    }
    return true;
}

// UTF-8 visual line wrapper
static void addWrappedLine(
    std::vector<BrowserLine> &lines, const String &rawText, uint16_t color, uint16_t bgColor, LineType type,
    const String &targetUrl, const String &jsAction, int inputIdx, int formIdx, bool isHeader,
    int maxVisualChars = 46
) {
    if (rawText.isEmpty()) {
        lines.push_back({"", color, bgColor, type, targetUrl, jsAction, inputIdx, formIdx, isHeader});
        return;
    }

    int byteStart = 0;
    const int totalBytes = static_cast<int>(rawText.length());

    while (byteStart < totalBytes) {
        int byteEnd = byteStart;
        int visualCount = 0;
        int lastSpaceByte = -1;

        while (byteEnd < totalBytes && visualCount < maxVisualChars) {
            uint8_t b = static_cast<uint8_t>(rawText[byteEnd]);
            if (b == ' ') lastSpaceByte = byteEnd;

            if (b < 0x80) {
                byteEnd++;
            } else if ((b & 0xE0) == 0xC0) {
                byteEnd += min(2, totalBytes - byteEnd);
            } else if ((b & 0xF0) == 0xE0) {
                byteEnd += min(3, totalBytes - byteEnd);
            } else if ((b & 0xF8) == 0xF0) {
                byteEnd += min(4, totalBytes - byteEnd);
            } else {
                byteEnd++;
            }
            visualCount++;
        }

        int takeBytes = byteEnd - byteStart;
        if (byteEnd < totalBytes && lastSpaceByte > byteStart + 6) { takeBytes = lastSpaceByte - byteStart; }

        lines.push_back(
            {rawText.substring(byteStart, byteStart + takeBytes),
             color,
             bgColor,
             type,
             targetUrl,
             jsAction,
             inputIdx,
             formIdx,
             isHeader}
        );
        byteStart += takeBytes;
        while (byteStart < totalBytes && rawText[byteStart] == ' ') byteStart++;
    }
}

// Fullscreen Image Viewer for Web Images
static void showBrowserImage(const String &url) {
    displayRedStripe("Loading Image...");
    String imgData;
    LauncherHttpResponse resp;
    bool ok = launcherHttpGetToString(url.c_str(), imgData, 98304, &resp);
    if (!ok || imgData.length() < 8) {
        displayError("Failed to load image");
        return;
    }

    const uint8_t *b = reinterpret_cast<const uint8_t *>(imgData.c_str());
    size_t len = imgData.length();

    // Check JPEG (0xFF, 0xD8)
    if (b[0] == 0xFF && b[1] == 0xD8) {
        if (JpegDec.decodeArray(const_cast<uint8_t *>(b), len)) {
            tft->fillScreen(BLACK);
            uint16_t iw = JpegDec.width;
            uint16_t ih = JpegDec.height;
            uint16_t ox = (iw < tftWidth) ? (tftWidth - iw) / 2 : 0;
            uint16_t oy = (ih < tftHeight) ? (tftHeight - ih) / 2 : 0;
            const bool prevSwap = tft->getSwapBytes();
            tft->setSwapBytes(false);

            while (JpegDec.readSwappedBytes()) {
                uint16_t *pixels = JpegDec.pImage;
                uint16_t mw = JpegDec.MCUWidth;
                uint16_t mh = JpegDec.MCUHeight;
                uint16_t dw = min(static_cast<int>(mw), static_cast<int>(iw) - JpegDec.MCUx * mw);
                uint16_t dh = min(static_cast<int>(mh), static_cast<int>(ih) - JpegDec.MCUy * mh);
                int dx = ox + JpegDec.MCUx * mw;
                int dy = oy + JpegDec.MCUy * mh;
                if (dx < tftWidth && dy < tftHeight) { tft->pushImage(dx, dy, dw, dh, pixels); }
            }
            tft->setSwapBytes(prevSwap);

            // Resolution info
            tft->setTextColor(WHITE, BLACK);
            tft->setTextSize(_fp);
            tft->drawString(String(iw) + "x" + String(ih) + " [Tap to close]", 4, tftHeight - 12);
            tft->display(false);

            while (true) {
                if (touchPoint.pressed) {
                    touchPoint.Clear();
                    break;
                }
                if (check(SelPress) || check(EscPress) || check(webEscPress)) break;
                vTaskDelay(pdMS_TO_TICKS(30));
            }
        } else {
            displayError("Invalid JPEG");
        }
        return;
    }

    // Check PNG (0x89, 'P', 'N', 'G')
    if (b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G') {
        static PNG png;
        static int pngOx = 0;
        static int pngOy = 0;
        auto pngDrawCb = [](PNGDRAW *pDraw) -> int {
            static uint16_t lineBuf[320];
            if (pDraw->iWidth > 320) return 0;
            png.getLineAsRGB565(pDraw, lineBuf, PNG_RGB565_LITTLE_ENDIAN, 0);
            tft->pushImage(pngOx, pngOy + pDraw->y, pDraw->iWidth, 1, lineBuf);
            return 1;
        };

        int rc = png.openRAM(const_cast<uint8_t *>(b), len, pngDrawCb);
        if (rc == PNG_SUCCESS) {
            tft->fillScreen(BLACK);
            pngOx = (png.getWidth() < tftWidth) ? (tftWidth - png.getWidth()) / 2 : 0;
            pngOy = (png.getHeight() < tftHeight) ? (tftHeight - png.getHeight()) / 2 : 0;
            png.decode(NULL, 0);
            int pw = png.getWidth();
            int ph = png.getHeight();
            png.close();

            tft->setTextColor(WHITE, BLACK);
            tft->setTextSize(_fp);
            tft->drawString(String(pw) + "x" + String(ph) + " [Tap to close]", 4, tftHeight - 12);
            tft->display(false);

            while (true) {
                if (touchPoint.pressed) {
                    touchPoint.Clear();
                    break;
                }
                if (check(SelPress) || check(EscPress) || check(webEscPress)) break;
                vTaskDelay(pdMS_TO_TICKS(30));
            }
        } else {
            displayError("Invalid PNG");
        }
        return;
    }

    displayError("Unsupported image format");
}

static void parseHtml(
    const String &html, const String &currentUrl, std::vector<BrowserLine> &lines,
    std::vector<BrowserInput> &inputs, std::vector<BrowserForm> &forms, std::map<String, String> &vars,
    std::map<String, String> &funcs, String &pageTitle
) {
    lines.clear();
    inputs.clear();
    forms.clear();
    pageTitle = "";

    bool inTag = false;
    bool inScript = false;
    bool inStyle = false;
    bool inTitle = false;
    bool inComment = false;
    bool isHeader = false;

    String currentText = "";
    String currentTag = "";
    String scriptBuffer = "";
    String currentHref = "";
    String currentOnClick = "";
    int activeFormIdx = -1;
    uint16_t currentColor = FGCOLOR;

    const size_t len = html.length();
    for (size_t i = 0; i < len; ++i) {
        char c = html[i];

        // HTML Comment check
        if (!inTag && !inScript && !inStyle && c == '<' && i + 3 < len && html[i + 1] == '!' &&
            html[i + 2] == '-' && html[i + 3] == '-') {
            inComment = true;
            i += 3;
            continue;
        }
        if (inComment) {
            if (c == '-' && i + 2 < len && html[i + 1] == '-' && html[i + 2] == '>') {
                inComment = false;
                i += 2;
            }
            continue;
        }

        if (c == '<' && !inScript && !inStyle) {
            inTag = true;
            currentTag = "";
            continue;
        }
        if (inTag && c == '>') {
            inTag = false;
            String tagTrim = currentTag;
            tagTrim.trim();
            int firstSpace = tagTrim.indexOf(' ');
            String tagName = (firstSpace >= 0) ? tagTrim.substring(0, firstSpace) : tagTrim;
            tagName.toLowerCase();

            if (tagName == "script") {
                inScript = true;
                scriptBuffer = "";
            } else if (tagName == "style") {
                inStyle = true;
            } else if (tagName == "title") {
                inTitle = true;
            } else if (tagName == "/title") {
                inTitle = false;
            } else if (tagName == "form") {
                String act = getTagAttr(currentTag, "action");
                String met = getTagAttr(currentTag, "method");
                if (met.isEmpty()) met = "GET";
                met.toUpperCase();
                forms.push_back({act, met, {}});
                activeFormIdx = forms.size() - 1;
            } else if (tagName == "/form") {
                activeFormIdx = -1;
            } else if (tagName == "input") {
                String itype = getTagAttr(currentTag, "type");
                if (itype.isEmpty()) itype = "text";
                itype.toLowerCase();
                String iname = getTagAttr(currentTag, "name");
                String ivalue = getTagAttr(currentTag, "value");
                String iplace = getTagAttr(currentTag, "placeholder");
                String ionclick = getTagAttr(currentTag, "onclick");

                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }

                if (itype == "hidden") {
                    inputs.push_back({itype, iname, ivalue, iplace, activeFormIdx});
                    if (activeFormIdx >= 0) forms[activeFormIdx].inputIndices.push_back(inputs.size() - 1);
                } else if (itype == "submit" || itype == "button") {
                    String label = ivalue.isEmpty() ? (itype == "submit" ? "Search" : "Button") : ivalue;
                    BrowserLine bl;
                    bl.text = "[ ▶ " + label + " ]";
                    bl.color = BGCOLOR;
                    bl.bgColor = ALCOLOR;
                    bl.type = (itype == "submit" ? LINE_SUBMIT : LINE_BUTTON);
                    bl.inputIndex = inputs.size();
                    bl.formIndex = activeFormIdx;
                    bl.jsAction = ionclick;
                    bl.isHeader = false;
                    lines.push_back(bl);
                    inputs.push_back({itype, iname, ivalue, iplace, activeFormIdx});
                    if (activeFormIdx >= 0) forms[activeFormIdx].inputIndices.push_back(inputs.size() - 1);
                } else {
                    String valDisp =
                        ivalue.isEmpty() ? (iplace.isEmpty() ? "________" : ("(" + iplace + ")")) : ivalue;
                    String label = iname.isEmpty() ? "Input" : iname;
                    BrowserLine bl;
                    bl.text = "[ 🔍 " + label + ": " + valDisp + " ]";
                    bl.color = WHITE;
                    bl.bgColor = DARKGREY;
                    bl.type = LINE_INPUT;
                    bl.inputIndex = inputs.size();
                    bl.formIndex = activeFormIdx;
                    bl.jsAction = ionclick;
                    bl.isHeader = false;
                    lines.push_back(bl);
                    inputs.push_back({itype, iname, ivalue, iplace, activeFormIdx});
                    if (activeFormIdx >= 0) forms[activeFormIdx].inputIndices.push_back(inputs.size() - 1);
                }
            } else if (tagName == "button") {
                String bonclick = getTagAttr(currentTag, "onclick");
                String btype = getTagAttr(currentTag, "type");
                if (btype.isEmpty()) btype = "submit";
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }
                BrowserLine bl;
                bl.text = "[ ▶ Button ]";
                bl.color = BGCOLOR;
                bl.bgColor = ALCOLOR;
                bl.type = (btype.equalsIgnoreCase("submit") ? LINE_SUBMIT : LINE_BUTTON);
                bl.inputIndex = -1;
                bl.formIndex = activeFormIdx;
                bl.jsAction = bonclick;
                bl.isHeader = false;
                lines.push_back(bl);
            } else if (tagName == "img") {
                String src = getTagAttr(currentTag, "src");
                String alt = getTagAttr(currentTag, "alt");
                if (!src.isEmpty()) {
                    if (!currentText.isEmpty()) {
                        addWrappedLine(
                            lines,
                            currentText,
                            currentColor,
                            BGCOLOR,
                            currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                            currentHref,
                            currentOnClick,
                            -1,
                            -1,
                            isHeader
                        );
                        currentText = "";
                    }
                    String resolvedSrc = resolveUrl(currentUrl, src);
                    String imgLabel =
                        alt.isEmpty() ? ("Image (" + src.substring(src.lastIndexOf('/') + 1) + ")") : alt;
                    BrowserLine bl;
                    bl.text = "[ 🖼 " + imgLabel + " ]";
                    bl.color = YELLOW;
                    bl.bgColor = DARKGREY;
                    bl.type = LINE_IMAGE;
                    bl.targetUrl = resolvedSrc;
                    bl.inputIndex = -1;
                    bl.formIndex = -1;
                    bl.isHeader = false;
                    lines.push_back(bl);
                }
            } else if (tagName == "a") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }
                currentHref = getTagAttr(currentTag, "href");
                currentOnClick = getTagAttr(currentTag, "onclick");
                currentColor = CYAN;
            } else if (tagName == "/a") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        CYAN,
                        BGCOLOR,
                        LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }
                currentHref = "";
                currentOnClick = "";
                currentColor = FGCOLOR;
            } else if (tagName == "br" || tagName == "br/" || tagName == "br /") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }
            } else if (tagName == "p" || tagName == "/p" || tagName == "div" || tagName == "/div") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }
            } else if (tagName == "tr" || tagName == "/tr") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }
            } else if (tagName == "td" || tagName == "th") {
                if (!currentText.isEmpty()) { currentText += " | "; }
            } else if (tagName == "li") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                }
                currentText = " • ";
            } else if (tagName == "blockquote") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                }
                currentText = "│ ";
                currentColor = YELLOW;
            } else if (tagName == "/blockquote") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }
                currentColor = FGCOLOR;
            } else if (tagName == "h1") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }
                lines.push_back({"", FGCOLOR, BGCOLOR, LINE_TEXT, "", "", -1, -1, false});
                isHeader = true;
                currentColor = ALCOLOR;
            } else if (tagName == "/h1") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        "=== " + currentText + " ===",
                        ALCOLOR,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        true
                    );
                    currentText = "";
                }
                lines.push_back({"", FGCOLOR, BGCOLOR, LINE_TEXT, "", "", -1, -1, false});
                isHeader = false;
                currentColor = FGCOLOR;
            } else if (tagName == "h2" || tagName == "h3") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }
                isHeader = true;
                currentColor = YELLOW;
            } else if (tagName == "/h2" || tagName == "/h3") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        "--- " + currentText + " ---",
                        YELLOW,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        true
                    );
                    currentText = "";
                }
                isHeader = false;
                currentColor = FGCOLOR;
            } else if (tagName == "b" || tagName == "strong") {
                if (currentHref.isEmpty()) currentColor = WHITE;
            } else if (tagName == "/b" || tagName == "/strong") {
                if (currentHref.isEmpty()) currentColor = FGCOLOR;
            } else if (tagName == "code" || tagName == "pre") {
                if (currentHref.isEmpty()) currentColor = GREEN;
            } else if (tagName == "/code" || tagName == "/pre") {
                if (currentHref.isEmpty()) currentColor = FGCOLOR;
            } else if (tagName == "hr" || tagName == "hr/") {
                if (!currentText.isEmpty()) {
                    addWrappedLine(
                        lines,
                        currentText,
                        currentColor,
                        BGCOLOR,
                        currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                        currentHref,
                        currentOnClick,
                        -1,
                        -1,
                        isHeader
                    );
                    currentText = "";
                }
                BrowserLine bl;
                bl.type = LINE_HR;
                lines.push_back(bl);
            }
            continue;
        }

        if (inTag) {
            currentTag += c;
            continue;
        }

        if (inScript) {
            if (c == '<' && i + 8 < len) {
                String peek = html.substring(i, i + 9);
                peek.toLowerCase();
                if (peek == "</script>") {
                    inScript = false;
                    i += 8;
                    bool nav = false;
                    String dwOut = "";
                    String mutUrl = currentUrl;
                    std::vector<String> dummyHist;
                    evalJs(scriptBuffer, mutUrl, dummyHist, vars, funcs, dwOut, nav);
                    if (!dwOut.isEmpty()) { currentText += dwOut; }
                    continue;
                }
            }
            scriptBuffer += c;
            continue;
        }

        if (inStyle) {
            if (c == '<' && i + 7 < len) {
                String peek = html.substring(i, i + 8);
                peek.toLowerCase();
                if (peek == "</style>") {
                    inStyle = false;
                    i += 7;
                }
            }
            continue;
        }

        if (inTitle) {
            if (c == '<') {
                inTitle = false;
                inTag = true;
                currentTag = "";
                continue;
            }
            pageTitle += c;
            continue;
        }

        // Normal text
        if (c == '\r') continue;
        if (c == '\n') {
            if (!currentText.isEmpty()) {
                addWrappedLine(
                    lines,
                    currentText,
                    currentColor,
                    BGCOLOR,
                    currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
                    currentHref,
                    currentOnClick,
                    -1,
                    -1,
                    isHeader
                );
                currentText = "";
            }
        } else if (c == '&') {
            String entity = "";
            size_t j = i + 1;
            while (j < len && j < i + 8 && html[j] != ';') { entity += html[j++]; }
            if (j < len && html[j] == ';') {
                i = j;
                if (entity == "nbsp") currentText += ' ';
                else if (entity == "amp") currentText += '&';
                else if (entity == "lt") currentText += '<';
                else if (entity == "gt") currentText += '>';
                else if (entity == "quot") currentText += '"';
                else if (entity == "apos" || entity == "#39") currentText += '\'';
                else if (entity.startsWith("#x")) {
                    long code = strtol(entity.substring(2).c_str(), nullptr, 16);
                    if (code > 0 && code < 128) currentText += static_cast<char>(code);
                } else if (entity.startsWith("#")) {
                    long code = entity.substring(1).toInt();
                    if (code > 0 && code < 128) currentText += static_cast<char>(code);
                } else currentText += ' ';
            } else {
                currentText += c;
            }
        } else {
            currentText += c;
        }
    }

    if (!currentText.isEmpty()) {
        addWrappedLine(
            lines,
            currentText,
            currentColor,
            BGCOLOR,
            currentHref.isEmpty() ? LINE_TEXT : LINE_LINK,
            currentHref,
            currentOnClick,
            -1,
            -1,
            isHeader
        );
    }
    if (lines.empty()) {
        lines.push_back(
            {"(Empty document or no text content)", DARKGREY, BGCOLOR, LINE_TEXT, "", "", -1, -1, false}
        );
    }
}

static void drawBrowserUI(
    const String &url, const String &pageTitle, const std::vector<BrowserLine> &lines, int scrollLine,
    int linesPerPage
) {
    tft->fillScreen(BGCOLOR);

    // Top Navigation Bar (y: 0..24)
    tft->fillRect(0, 0, tftWidth, 24, blendColor565(BGCOLOR, ALCOLOR, 28));
    tft->drawFastHLine(0, 24, tftWidth, ALCOLOR);

    // [ < ] Button
    tft->fillRoundRect(2, 2, 22, 20, 3, DARKGREY);
    tft->setTextColor(WHITE, DARKGREY);
    tft->setTextSize(_fp);
    tft->drawString("<", 9, 7);

    // URL Box
    tft->fillRoundRect(26, 2, tftWidth - 110, 20, 3, BGCOLOR);
    tft->drawRoundRect(26, 2, tftWidth - 110, 20, 3, ALCOLOR);
    tft->setTextColor(FGCOLOR, BGCOLOR);
    String displayUrl = url;
    if (displayUrl.startsWith("http://")) displayUrl = displayUrl.substring(7);
    else if (displayUrl.startsWith("https://")) displayUrl = displayUrl.substring(8);
    int maxUrlChars = (tftWidth - 120) / (LW * _fp);
    if (static_cast<int>(displayUrl.length()) > maxUrlChars) {
        displayUrl = displayUrl.substring(0, maxUrlChars - 2) + "..";
    }
    tft->drawString(displayUrl, 30, 7);

    // [Go] Button
    tft->fillRoundRect(tftWidth - 82, 2, 26, 20, 3, ALCOLOR);
    tft->setTextColor(BGCOLOR, ALCOLOR);
    tft->drawString("Go", tftWidth - 76, 7);

    // [★] Bookmarks Button
    tft->fillRoundRect(tftWidth - 54, 2, 24, 20, 3, DARKGREY);
    tft->setTextColor(YELLOW, DARKGREY);
    tft->drawString("*", tftWidth - 46, 7);

    // [X] Exit Button
    tft->fillRoundRect(tftWidth - 28, 2, 26, 20, 3, RED);
    tft->setTextColor(WHITE, RED);
    tft->drawString("X", tftWidth - 20, 7);

    // Content Area (y: 26..218)
    const int startY = 28;
    const int lineHeight = 11;
    const int totalLines = static_cast<int>(lines.size());
    for (int i = 0; i < linesPerPage && (scrollLine + i) < totalLines; ++i) {
        const BrowserLine &bl = lines[scrollLine + i];
        int y = startY + i * lineHeight;

        if (bl.type == LINE_INPUT) {
            tft->fillRoundRect(4, y, tftWidth - 8, lineHeight, 2, DARKGREY);
            tft->drawRoundRect(4, y, tftWidth - 8, lineHeight, 2, WHITE);
            tft->setTextColor(WHITE, DARKGREY);
            tft->setTextSize(_fp);
            tft->drawString(bl.text, 8, y + 1);
        } else if (bl.type == LINE_BUTTON || bl.type == LINE_SUBMIT) {
            int btnW = min(static_cast<int>(bl.text.length()) * (LW * _fp) + 14, tftWidth - 8);
            tft->fillRoundRect(4, y, btnW, lineHeight, 3, ALCOLOR);
            tft->setTextColor(BGCOLOR, ALCOLOR);
            tft->setTextSize(_fp);
            tft->drawString(bl.text, 8, y + 1);
        } else if (bl.type == LINE_IMAGE) {
            int btnW = min(static_cast<int>(bl.text.length()) * (LW * _fp) + 16, tftWidth - 8);
            tft->fillRoundRect(4, y, btnW, lineHeight, 3, blendColor565(BGCOLOR, ALCOLOR, 40));
            tft->drawRoundRect(4, y, btnW, lineHeight, 3, YELLOW);
            tft->setTextColor(YELLOW, blendColor565(BGCOLOR, ALCOLOR, 40));
            tft->setTextSize(_fp);
            tft->drawString(bl.text, 8, y + 1);
        } else if (bl.type == LINE_LINK) {
            tft->setTextColor(CYAN, BGCOLOR);
            tft->setTextSize(_fp);
            tft->drawString(bl.text, 4, y);
            int strW = bl.text.length() * (LW * _fp);
            tft->drawFastHLine(4, y + lineHeight - 1, min(strW, tftWidth - 8), CYAN);
        } else if (bl.type == LINE_HR) {
            tft->drawFastHLine(4, y + lineHeight / 2, tftWidth - 8, DARKGREY);
        } else {
            tft->setTextColor(bl.color, BGCOLOR);
            tft->setTextSize(_fp);
            tft->drawString(bl.text, 4, y);
        }
    }

    // Bottom Status Bar (y: 220..240)
    tft->fillRect(0, 220, tftWidth, 20, blendColor565(BGCOLOR, ALCOLOR, 20));
    tft->drawFastHLine(0, 220, tftWidth, DARKGREY);

    int curPage = totalLines > 0 ? (scrollLine / linesPerPage + 1) : 1;
    int maxPages = totalLines > 0 ? ((totalLines + linesPerPage - 1) / linesPerPage) : 1;
    String statusStr = "P." + String(curPage) + "/" + String(maxPages);
    if (!pageTitle.isEmpty()) {
        String cleanTitle = pageTitle;
        cleanTitle.trim();
        int maxTitleChars = (tftWidth - 140) / (LW * _fp);
        if (static_cast<int>(cleanTitle.length()) > maxTitleChars) {
            cleanTitle = cleanTitle.substring(0, maxTitleChars - 2) + "..";
        }
        statusStr += " | " + cleanTitle;
    }
    tft->setTextColor(FGCOLOR, blendColor565(BGCOLOR, ALCOLOR, 20));
    tft->setTextSize(_fp);
    tft->drawString(statusStr, 6, 225);

    // Scroll Controls [ ▲ Up ] [ ▼ Down ]
    tft->fillRoundRect(tftWidth - 110, 221, 50, 18, 3, DARKGREY);
    tft->setTextColor(WHITE, DARKGREY);
    tft->drawString("^ Up", tftWidth - 100, 225);

    tft->fillRoundRect(tftWidth - 56, 221, 54, 18, 3, DARKGREY);
    tft->setTextColor(WHITE, DARKGREY);
    tft->drawString("v Down", tftWidth - 48, 225);

    tft->display(false);
}

static bool fetchUrl(
    const String &url, std::vector<BrowserLine> &lines, std::vector<BrowserInput> &inputs,
    std::vector<BrowserForm> &forms, std::map<String, String> &vars, std::map<String, String> &funcs,
    String &pageTitle
) {
    displayRedStripe("Connecting...");
    LauncherHttpResponse resp;
    String body;
    bool ok = launcherHttpGetToString(url.c_str(), body, 49152, &resp);
    if ((!ok && body.isEmpty()) || resp.status >= 400 || (resp.status == 0 && body.isEmpty())) {
        lines.clear();
        inputs.clear();
        forms.clear();
        pageTitle = "Error";
        lines.push_back(
            {"HTTP Error: " + (resp.status > 0 ? String(resp.status) : "Connection failed"),
             RED,
             BGCOLOR,
             LINE_TEXT,
             "",
             "",
             -1,
             -1,
             true}
        );
        lines.push_back({"", FGCOLOR, BGCOLOR, LINE_TEXT, "", "", -1, -1, false});
        lines.push_back({"Could not load: " + url, FGCOLOR, BGCOLOR, LINE_TEXT, "", "", -1, -1, false});
        lines.push_back({"", FGCOLOR, BGCOLOR, LINE_TEXT, "", "", -1, -1, false});
        lines.push_back(
            {"Check WiFi connection or try another URL.", DARKGREY, BGCOLOR, LINE_TEXT, "", "", -1, -1, false}
        );
        return false;
    }

    parseHtml(body, url, lines, inputs, forms, vars, funcs, pageTitle);
    return true;
}

static bool fetchUrlPost(
    const String &url, const String &postBody, std::vector<BrowserLine> &lines,
    std::vector<BrowserInput> &inputs, std::vector<BrowserForm> &forms, std::map<String, String> &vars,
    std::map<String, String> &funcs, String &pageTitle
) {
    displayRedStripe("Submitting...");
    LauncherHttpResponse resp;
    String body;
    bool ok = launcherHttpPost(url.c_str(), postBody.c_str(), postBody.length(), body, 49152, &resp);
    if ((!ok && body.isEmpty()) || resp.status >= 400 || (resp.status == 0 && body.isEmpty())) {
        lines.clear();
        inputs.clear();
        forms.clear();
        pageTitle = "POST Error";
        lines.push_back(
            {"POST Error: " + (resp.status > 0 ? String(resp.status) : "Connection failed"),
             RED,
             BGCOLOR,
             LINE_TEXT,
             "",
             "",
             -1,
             -1,
             true}
        );
        lines.push_back({"", FGCOLOR, BGCOLOR, LINE_TEXT, "", "", -1, -1, false});
        lines.push_back({"Target: " + url, FGCOLOR, BGCOLOR, LINE_TEXT, "", "", -1, -1, false});
        return false;
    }

    parseHtml(body, url, lines, inputs, forms, vars, funcs, pageTitle);
    return true;
}

static String pickBookmark(const String &current) {
    std::vector<Option> bmarks = {
        {"FrogFind (MCU Web Search)",  []() {}},
        {"Weather wttr.in (Forecast)", []() {}},
        {"Wikipedia (Mobile Lite)",    []() {}},
        {"World's 1st Website (CERN)", []() {}},
        {"Hacker News (Lite)",         []() {}},
        {"My Public IP (icanhazip)",   []() {}},
        {"Custom URL",                 []() {}},
        {"Back",                       []() {}}
    };

    int sel = loopOptions(bmarks, false);
    if (sel == 0) return "http://frogfind.com";
    if (sel == 1) return "http://wttr.in/?format=3";
    if (sel == 2) return "http://en.m.wikipedia.org";
    if (sel == 3) return "http://info.cern.ch/hypertext/WWW/TheProject.html";
    if (sel == 4) return "http://news.ycombinator.com";
    if (sel == 5) return "http://icanhazip.com";
    if (sel == 6) {
        String u = keyboard(current.isEmpty() ? "http://" : current, 160, "Enter Web URL:");
        return (u == String(KEY_ESCAPE) || u.isEmpty()) ? current : u;
    }
    return current;
}

} // namespace

void runBrowserApp() {
    if (!hostedWifiAvailable) {
        displayError("No WiFi available");
        return;
    }
    if (!launcherWifiIsConnected() && !ensureWifiConnected()) {
        displayError("WiFi required for Browser");
        return;
    }

    String currentUrl = "http://frogfind.com";
    std::vector<String> history;
    std::vector<BrowserLine> lines;
    std::vector<BrowserInput> inputs;
    std::vector<BrowserForm> forms;
    std::map<String, String> jsVars;
    std::map<String, String> jsFuncs;
    String pageTitle = "";

    fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);

    int scrollLine = 0;
    const int linesPerPage = 17;
    const int lineHeight = 11;
    bool redraw = true;
    bool inBrowser = true;

    while (inBrowser && !returnToMenu) {
        if (redraw) {
            drawBrowserUI(currentUrl, pageTitle, lines, scrollLine, linesPerPage);
            redraw = false;
        }

        if (touchPoint.pressed) {
            int tx = touchPoint.x;
            int ty = touchPoint.y;
            touchPoint.Clear();

            // Top Bar Click (y: 0..26)
            if (ty < 26) {
                if (tx < 26) {
                    // [ < ] Back in history
                    if (!history.empty()) {
                        currentUrl = history.back();
                        history.pop_back();
                        scrollLine = 0;
                        fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
                        redraw = true;
                        continue;
                    } else {
                        inBrowser = false;
                        break;
                    }
                } else if (tx >= tftWidth - 28) {
                    // [X] Exit
                    inBrowser = false;
                    break;
                } else if (tx >= tftWidth - 54 && tx < tftWidth - 28) {
                    // [★] Bookmarks
                    String chosen = pickBookmark(currentUrl);
                    if (chosen != currentUrl && !chosen.isEmpty()) {
                        history.push_back(currentUrl);
                        currentUrl = chosen;
                        scrollLine = 0;
                        fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
                    }
                    redraw = true;
                    continue;
                } else if (tx >= tftWidth - 82 && tx < tftWidth - 54) {
                    // [Go] Reload
                    scrollLine = 0;
                    fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
                    redraw = true;
                    continue;
                } else {
                    // URL Box Click -> Edit URL
                    String newUrl = keyboard(currentUrl, 160, "Enter Web URL:");
                    if (!newUrl.isEmpty() && newUrl != String(KEY_ESCAPE)) {
                        history.push_back(currentUrl);
                        currentUrl = newUrl;
                        scrollLine = 0;
                        fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
                    }
                    redraw = true;
                    continue;
                }
            }

            // Bottom Bar Click (y >= 220)
            if (ty >= 220) {
                if (tx >= tftWidth - 110 && tx < tftWidth - 56) {
                    // [▲ Up]
                    scrollLine = max(0, scrollLine - (linesPerPage - 2));
                    redraw = true;
                    continue;
                } else if (tx >= tftWidth - 56) {
                    // [▼ Down]
                    if (scrollLine + linesPerPage < static_cast<int>(lines.size())) {
                        scrollLine =
                            min(static_cast<int>(lines.size()) - linesPerPage,
                                scrollLine + (linesPerPage - 2));
                        if (scrollLine < 0) scrollLine = 0;
                    }
                    redraw = true;
                    continue;
                }
            }

            // Middle Content Tap (y: 26..219)
            if (ty >= 26 && ty < 220) {
                int clickedLineIdx = scrollLine + (ty - 28) / lineHeight;
                if (clickedLineIdx >= 0 && clickedLineIdx < static_cast<int>(lines.size())) {
                    BrowserLine &bl = lines[clickedLineIdx];

                    // 1. Clicked on Image -> open fullscreen viewer!
                    if (bl.type == LINE_IMAGE) {
                        showBrowserImage(bl.targetUrl);
                        redraw = true;
                        continue;
                    }

                    // 2. Clicked on a Link
                    if (bl.type == LINE_LINK) {
                        if (bl.targetUrl.startsWith("javascript:")) {
                            String js = bl.targetUrl.substring(11);
                            bool nav = false;
                            String dwOut = "";
                            evalJs(js, currentUrl, history, jsVars, jsFuncs, dwOut, nav);
                            if (nav) {
                                scrollLine = 0;
                                fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
                            }
                            redraw = true;
                            continue;
                        } else if (!bl.targetUrl.isEmpty()) {
                            String resolved = resolveUrl(currentUrl, bl.targetUrl);
                            if (!resolved.isEmpty()) {
                                history.push_back(currentUrl);
                                currentUrl = resolved;
                                scrollLine = 0;
                                fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
                                redraw = true;
                                continue;
                            }
                        }
                        if (!bl.jsAction.isEmpty()) {
                            bool nav = false;
                            String dwOut = "";
                            evalJs(bl.jsAction, currentUrl, history, jsVars, jsFuncs, dwOut, nav);
                            if (nav) {
                                scrollLine = 0;
                                fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
                            }
                            redraw = true;
                            continue;
                        }
                    }

                    // 3. Clicked on an Input field
                    if (bl.type == LINE_INPUT) {
                        int inpIdx = bl.inputIndex;
                        if (inpIdx >= 0 && inpIdx < static_cast<int>(inputs.size())) {
                            BrowserInput &inp = inputs[inpIdx];
                            String prompt = "Input ";
                            if (!inp.placeholder.isEmpty()) prompt += inp.placeholder;
                            else if (!inp.name.isEmpty()) prompt += inp.name;
                            else prompt += "text";
                            prompt += ":";
                            String newVal = keyboard(inp.value, 160, prompt);
                            if (newVal != String(KEY_ESCAPE)) {
                                inp.value = newVal;
                                String valDisp = inp.value.isEmpty() ? (inp.placeholder.isEmpty()
                                                                            ? "________"
                                                                            : ("(" + inp.placeholder + ")"))
                                                                     : inp.value;
                                bl.text = "[ 🔍 " + (inp.name.isEmpty() ? "Input" : inp.name) + ": " +
                                          valDisp + " ]";
                            }
                            redraw = true;
                            continue;
                        }
                    }

                    // 4. Clicked on a Submit or Button
                    if (bl.type == LINE_SUBMIT || bl.type == LINE_BUTTON) {
                        if (!bl.jsAction.isEmpty()) {
                            bool nav = false;
                            String dwOut = "";
                            evalJs(bl.jsAction, currentUrl, history, jsVars, jsFuncs, dwOut, nav);
                            if (nav) {
                                scrollLine = 0;
                                fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
                                redraw = true;
                                continue;
                            }
                        }
                        int fIdx = bl.formIndex;
                        if (fIdx >= 0 && fIdx < static_cast<int>(forms.size())) {
                            BrowserForm &form = forms[fIdx];
                            String target =
                                form.action.isEmpty() ? currentUrl : resolveUrl(currentUrl, form.action);
                            if (form.method == "POST") {
                                String postBody = "";
                                for (int fi : form.inputIndices) {
                                    if (fi >= 0 && fi < static_cast<int>(inputs.size())) {
                                        if (!inputs[fi].name.isEmpty()) {
                                            if (!postBody.isEmpty()) postBody += "&";
                                            postBody += urlEncode(inputs[fi].name) + "=" +
                                                        urlEncode(inputs[fi].value);
                                        }
                                    }
                                }
                                history.push_back(currentUrl);
                                currentUrl = target;
                                scrollLine = 0;
                                fetchUrlPost(
                                    currentUrl, postBody, lines, inputs, forms, jsVars, jsFuncs, pageTitle
                                );
                                redraw = true;
                                continue;
                            } else {
                                // GET Form
                                String query = "";
                                for (int fi : form.inputIndices) {
                                    if (fi >= 0 && fi < static_cast<int>(inputs.size())) {
                                        if (!inputs[fi].name.isEmpty()) {
                                            if (!query.isEmpty()) query += "&";
                                            query += urlEncode(inputs[fi].name) + "=" +
                                                     urlEncode(inputs[fi].value);
                                        }
                                    }
                                }
                                String fullUrl = target;
                                if (!query.isEmpty()) {
                                    fullUrl += (fullUrl.indexOf('?') >= 0 ? "&" : "?") + query;
                                }
                                history.push_back(currentUrl);
                                currentUrl = fullUrl;
                                scrollLine = 0;
                                fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
                                redraw = true;
                                continue;
                            }
                        }
                        redraw = true;
                        continue;
                    }
                }

                // If tapped on empty text: scroll
                if (ty < 125) {
                    scrollLine = max(0, scrollLine - (linesPerPage - 2));
                } else {
                    if (scrollLine + linesPerPage < static_cast<int>(lines.size())) {
                        scrollLine += (linesPerPage - 2);
                        if (scrollLine > static_cast<int>(lines.size()) - 1) {
                            scrollLine = static_cast<int>(lines.size()) - 1;
                        }
                    }
                }
                redraw = true;
            }
        }

        // Hardware / Navigation Buttons
        if (check(PrevPress) || check(UpPress)) {
            scrollLine = max(0, scrollLine - (linesPerPage - 2));
            redraw = true;
        }
        if (check(NextPress) || check(DownPress)) {
            if (scrollLine + linesPerPage < static_cast<int>(lines.size())) {
                scrollLine =
                    min(static_cast<int>(lines.size()) - linesPerPage, scrollLine + (linesPerPage - 2));
                if (scrollLine < 0) scrollLine = 0;
            }
            redraw = true;
        }
        if (check(EscPress) || check(webEscPress)) {
            if (!history.empty()) {
                currentUrl = history.back();
                history.pop_back();
                scrollLine = 0;
                fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
                redraw = true;
            } else {
                inBrowser = false;
                break;
            }
        }
        if (check(SelPress)) {
            String chosen = pickBookmark(currentUrl);
            if (chosen != currentUrl && !chosen.isEmpty()) {
                history.push_back(currentUrl);
                currentUrl = chosen;
                scrollLine = 0;
                fetchUrl(currentUrl, lines, inputs, forms, jsVars, jsFuncs, pageTitle);
            }
            redraw = true;
        }

        vTaskDelay(pdMS_TO_TICKS(30));
    }

    tft->fillScreen(BGCOLOR);
}