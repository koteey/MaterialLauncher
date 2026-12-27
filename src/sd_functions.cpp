#include "sd_functions.h"
#include "app_registry.h"
#include "backup_manager.h"
#include "display.h"
#include "firmware_metadata.h"
#include "firmware_icon.h"
#include "esp_log.h"
#include "idf/idf_update.h"
#include "idf/launcher_platform.h"
#include "material_trace.h"
#include "install_shared.h"
#include "littlefs_patch.h"
#include "mykeyboard.h"
#include "onlineLauncher.h"
#include "partition_install_layout.h"
#include "partition_table_model.h"
#include "py_runner.h"
#include "ram_profile.h"
#include "settings.h"
#include "ui_text.h"
#include "utils.h"
#include "zip_utils.h"
#include <JPEGDecoder.h>
#include <PNGdec.h>
#include <algorithm>
#include <esp_app_format.h>
#include <esp_image_format.h>
#include <esp_partition.h>
#include <esp_ota_ops.h>
#include <functional>
#include <globals.h>
#include <memory>
#ifdef SDCARD_SPI_HOST
// Boards whose display driver claims the default SPI host (HSPI) pick another one here.
SPIClass sdcardSPI(SDCARD_SPI_HOST);
#else
SPIClass sdcardSPI;
#endif
String fileToCopy;
String fileToUse;
static String lastSdFolder = "/";
static String sdFolderSelectionPath;

static bool waitFileViewerExit();

static File imageFile;
static PNG *pngDecoder = nullptr;
static int16_t pngX = 0;
static int16_t pngY = 0;

static void drawImageViewerControls() {
#if defined(HAS_TOUCH) && !defined(HAS_TOUCH_NO_BORDER)
    const int16_t top = tftHeight;
    const int16_t buttonWidth = tftWidth / 5;
    tft->fillRect(0, top, tftWidth, tft->height() - top, BGCOLOR);
    tft->drawRect(0, top, tftWidth, tft->height() - top, FGCOLOR);
    tft->drawCentreString("<", buttonWidth / 2, top + 4, 2);
    tft->drawCentreString("^", buttonWidth + buttonWidth / 2, top + 4, 2);
    tft->drawCentreString(ML_TEXT("SEL", "ОК"), tftWidth / 2, top + 7, 1);
    tft->drawCentreString("v", buttonWidth * 3 + buttonWidth / 2, top + 4, 2);
    tft->drawCentreString(">", buttonWidth * 4 + buttonWidth / 2, top + 4, 2);
#endif
}

static void *pngOpen(const char *filename, int32_t *size) {
    imageFile = SDM.open(filename, FILE_READ);
    if (!imageFile) {
        *size = 0;
        return nullptr;
    }
    *size = imageFile.size();
    return &imageFile;
}

static void pngClose(void *) {
    if (imageFile) imageFile.close();
}

static int32_t pngRead(PNGFILE *, uint8_t *buffer, int32_t length) {
    return imageFile ? imageFile.read(buffer, length) : 0;
}

static int32_t pngSeek(PNGFILE *, int32_t position) {
    return imageFile && imageFile.seek(position) ? position : -1;
}

static int pngDraw(PNGDRAW *draw) {
    static uint16_t line[320];
    if (!pngDecoder || draw->iWidth > 320) return 0;
    pngDecoder->getLineAsRGB565(draw, line, PNG_RGB565_LITTLE_ENDIAN, 0);
    tft->pushImage(pngX, pngY + draw->y, draw->iWidth, 1, line);
    return 1;
}

static bool showJpegFile(const String &path) {
    if (!SDM.exists(path)) return false;
    std::unique_ptr<uint8_t[]> jpegData;
    size_t jpegSize = 0;
    bool useArray = JpegDec.decodeSdFile(path.c_str()) <= 0;
    if (useArray) {
        JpegDec.abort();
        File file = SDM.open(path, FILE_READ);
        jpegSize = file ? file.size() : 0;
        if (!file || jpegSize == 0 || jpegSize > 512 * 1024) {
            if (file) file.close();
            return false;
        }
        jpegData.reset(new (std::nothrow) uint8_t[jpegSize]);
        if (!jpegData || file.read(jpegData.get(), jpegSize) != jpegSize) {
            file.close();
            return false;
        }
        file.close();
        if (!JpegDec.decodeArray(jpegData.get(), jpegSize)) {
            JpegDec.abort();
            return false;
        }
    }

    uint16_t imageWidth = JpegDec.width;
    uint16_t imageHeight = JpegDec.height;
    uint16_t x = imageWidth < tftWidth ? (tftWidth - imageWidth) / 2 : 0;
    uint16_t y = imageHeight < tftHeight ? (tftHeight - imageHeight) / 2 : 0;
    const bool previousSwapBytes = tft->getSwapBytes();
    tft->setSwapBytes(false);
    const int16_t maxOffsetX = imageWidth > tftWidth ? imageWidth - tftWidth : 0;
    const int16_t maxOffsetY = imageHeight > tftHeight ? imageHeight - tftHeight : 0;
    int16_t offsetX = 0;
    int16_t offsetY = 0;
    auto render = [&](int16_t currentOffsetX, int16_t currentOffsetY) {
        if (useArray) {
            if (!JpegDec.decodeArray(jpegData.get(), jpegSize)) return;
        } else if (JpegDec.decodeSdFile(path.c_str()) <= 0) {
            return;
        }
        tft->fillScreen(BGCOLOR);
        const int16_t drawOriginX = imageWidth < tftWidth ? (tftWidth - imageWidth) / 2 : 0;
        const int16_t drawOriginY = imageHeight < tftHeight ? (tftHeight - imageHeight) / 2 : 0;
        while (JpegDec.readSwappedBytes()) {
            const uint16_t mcuWidth = JpegDec.MCUWidth;
            const uint16_t mcuHeight = JpegDec.MCUHeight;
            const uint16_t rightWidth = imageWidth % mcuWidth == 0 ? mcuWidth : imageWidth % mcuWidth;
            const uint16_t bottomHeight = imageHeight % mcuHeight == 0 ? mcuHeight : imageHeight % mcuHeight;
            uint16_t drawWidth = (JpegDec.MCUx + 1) * mcuWidth <= imageWidth ? mcuWidth : rightWidth;
            uint16_t drawHeight = (JpegDec.MCUy + 1) * mcuHeight <= imageHeight ? mcuHeight : bottomHeight;
            uint16_t *pixels = JpegDec.pImage;
            int16_t drawX = drawOriginX + JpegDec.MCUx * mcuWidth - currentOffsetX;
            int16_t drawY = drawOriginY + JpegDec.MCUy * mcuHeight - currentOffsetY;
            if (drawX >= tftWidth || drawY >= tftHeight || drawX + drawWidth <= 0 || drawY + drawHeight <= 0)
                continue;
            if (drawX < 0) {
                pixels += -drawX;
                drawWidth += drawX;
                drawX = 0;
            }
            if (drawY < 0) {
                pixels += static_cast<int16_t>(-drawY) * mcuWidth;
                drawHeight += drawY;
                drawY = 0;
            }
            if (drawX + drawWidth > tftWidth) drawWidth = tftWidth - drawX;
            if (drawY + drawHeight > tftHeight) drawHeight = tftHeight - drawY;
            if (drawWidth == mcuWidth && drawHeight == mcuHeight) {
                tft->pushImage(drawX, drawY, drawWidth, drawHeight, pixels);
            } else if (drawWidth > 0 && drawHeight > 0) {
                for (uint16_t row = 0; row < drawHeight; ++row) {
                    tft->pushImage(drawX, drawY + row, drawWidth, 1, pixels + row * mcuWidth);
                }
            }
            yield();
        }
        JpegDec.abort();
        drawImageViewerControls();
        tft->display(false);
    };
    render(offsetX, offsetY);
    resetGlobals();
    while (true) {
        if (check(EscPress) || check(SelPress)) break;
        bool moved = false;
        if (check(PrevPress) && offsetX > 0) {
            offsetX = std::max<int16_t>(0, offsetX - 24);
            moved = true;
        }
        if (check(NextPress) && offsetX < maxOffsetX) {
            offsetX = std::min<int16_t>(maxOffsetX, offsetX + 24);
            moved = true;
        }
        if (check(UpPress) && offsetY > 0) {
            offsetY = std::max<int16_t>(0, offsetY - 24);
            moved = true;
        }
        if (check(DownPress) && offsetY < maxOffsetY) {
            offsetY = std::min<int16_t>(maxOffsetY, offsetY + 24);
            moved = true;
        }
#if defined(HAS_TOUCH)
        if (touchPoint.pressed) {
            const int16_t touchX = touchPoint.x;
            const int16_t touchY = touchPoint.y;
            touchPoint.Clear();
            if (touchX < 58 && touchY < 38) break;
            if (touchY >= tftHeight) {
                const int16_t button = touchX / (tftWidth / 5);
                if (button == 0 && offsetX > 0) offsetX = std::max<int16_t>(0, offsetX - 24);
                else if (button == 1 && offsetY > 0) offsetY = std::max<int16_t>(0, offsetY - 24);
                else if (button == 2) break;
                else if (button == 3 && offsetY < maxOffsetY)
                    offsetY = std::min<int16_t>(maxOffsetY, offsetY + 24);
                else if (button >= 4 && offsetX < maxOffsetX)
                    offsetX = std::min<int16_t>(maxOffsetX, offsetX + 24);
                else continue;
                render(offsetX, offsetY);
                resetGlobals();
            }
        }
#endif
        if (moved) {
            render(offsetX, offsetY);
            resetGlobals();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    resetGlobals();
    tft->setSwapBytes(previousSwapBytes);
    resetTftDisplay();
    tft->display();
    return true;
}

static bool showPngFile(const String &path) {
    if (!SDM.exists(path)) return false;
    std::unique_ptr<PNG> decoder(new (std::nothrow) PNG());
    if (!decoder) return false;
    pngDecoder = decoder.get();
    int16_t result = pngDecoder->open(path.c_str(), pngOpen, pngClose, pngRead, pngSeek, pngDraw);
    if (result != PNG_SUCCESS || pngDecoder->getWidth() == 0 || pngDecoder->getHeight() == 0 ||
        pngDecoder->getWidth() > 2048 || pngDecoder->getHeight() > 2048) {
        pngDecoder = nullptr;
        return false;
    }
    const int16_t imageWidth = pngDecoder->getWidth();
    const int16_t imageHeight = pngDecoder->getHeight();
    const int16_t maxOffsetX = imageWidth > tftWidth ? imageWidth - tftWidth : 0;
    const int16_t maxOffsetY = imageHeight > tftHeight ? imageHeight - tftHeight : 0;
    int16_t offsetX = 0;
    int16_t offsetY = 0;
    auto render = [&](int16_t currentOffsetX, int16_t currentOffsetY) {
        pngX = (imageWidth < tftWidth ? (tftWidth - imageWidth) / 2 : 0) - currentOffsetX;
        pngY = (imageHeight < tftHeight ? (tftHeight - imageHeight) / 2 : 0) - currentOffsetY;
        tft->fillScreen(BGCOLOR);
        pngDecoder = decoder.get();
        pngDecoder->close();
        int16_t decodeResult = pngDecoder->open(path.c_str(), pngOpen, pngClose, pngRead, pngSeek, pngDraw);
        if (decodeResult == PNG_SUCCESS) decodeResult = pngDecoder->decode(nullptr, 0);
        if (decodeResult != PNG_SUCCESS) return;
        drawImageViewerControls();
        tft->display(false);
    };
    render(offsetX, offsetY);
    resetGlobals();
    while (true) {
        if (check(EscPress) || check(SelPress)) break;
        bool moved = false;
        if (check(PrevPress) && offsetX > 0) {
            offsetX = std::max<int16_t>(0, offsetX - 24);
            moved = true;
        }
        if (check(NextPress) && offsetX < maxOffsetX) {
            offsetX = std::min<int16_t>(maxOffsetX, offsetX + 24);
            moved = true;
        }
        if (check(UpPress) && offsetY > 0) {
            offsetY = std::max<int16_t>(0, offsetY - 24);
            moved = true;
        }
        if (check(DownPress) && offsetY < maxOffsetY) {
            offsetY = std::min<int16_t>(maxOffsetY, offsetY + 24);
            moved = true;
        }
#if defined(HAS_TOUCH)
        if (touchPoint.pressed) {
            const int16_t touchX = touchPoint.x;
            const int16_t touchY = touchPoint.y;
            touchPoint.Clear();
            if (touchX < 58 && touchY < 38) break;
            if (touchY >= tftHeight) {
                const int16_t button = touchX / (tftWidth / 5);
                if (button == 0 && offsetX > 0) offsetX = std::max<int16_t>(0, offsetX - 24);
                else if (button == 1 && offsetY > 0) offsetY = std::max<int16_t>(0, offsetY - 24);
                else if (button == 2) break;
                else if (button == 3 && offsetY < maxOffsetY)
                    offsetY = std::min<int16_t>(maxOffsetY, offsetY + 24);
                else if (button >= 4 && offsetX < maxOffsetX)
                    offsetX = std::min<int16_t>(maxOffsetX, offsetX + 24);
                else continue;
                render(offsetX, offsetY);
                resetGlobals();
            }
        }
#endif
        if (moved) {
            render(offsetX, offsetY);
            resetGlobals();
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    resetGlobals();
    pngDecoder->close();
    pngDecoder = nullptr;
    resetTftDisplay();
    tft->display(false);
    return true;
}

static bool waitFileViewerExit() {
    resetGlobals();
    while (true) {
        if (check(EscPress) || check(PrevPress) || check(SelPress)) {
            resetGlobals();
            resetTftDisplay();
            tft->display(false);
            return true;
        }
#if defined(HAS_TOUCH)
        if (touchPoint.pressed) {
            touchPoint.Clear();
            resetGlobals();
            resetTftDisplay();
            tft->display(false);
            return true;
        }
#endif
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void showTextFile(const String &path) {
    File file = SDM.open(path, FILE_READ);
    if (!file || file.isDirectory()) {
        displayError(ML_TEXT("Cannot open text file", "Файл не открывается"));
        return;
    }

    const size_t maxViewBytes = 8192;
    String content;
    content.reserve(std::min<size_t>(file.size(), maxViewBytes));
    char buffer[128];
    size_t remaining = maxViewBytes;
    while (remaining > 0 && file.available()) {
        size_t readSize = std::min(sizeof(buffer), remaining);
        int count = file.readBytes(buffer, readSize);
        if (count <= 0) break;
        content.concat(buffer, count);
        remaining -= static_cast<size_t>(count);
    }
    file.close();

    std::vector<String> lines;
    String line;
    const uint16_t charsPerLine = std::max<uint16_t>(1, (tftWidth - 8) / (LW * _fm));
    unsigned columns = 0;
    for (size_t i = 0; i < content.length(); ++i) {
        char c = content[i];
        if (c == '\r') continue;
        bool lead = (c & 0xC0) != 0x80;
        if (c == '\n' || (lead && columns >= charsPerLine)) {
            lines.push_back(line);
            line = "";
            columns = 0;
            if (c != '\n') line += c;
        } else {
            line += c;
        }
        if (lead && c != '\n') ++columns;
    }
    if (!line.isEmpty() || lines.empty()) lines.push_back(line);

    const uint16_t lineHeight = LH * _fm;
    const uint16_t contentTop = lineHeight + 2;
    const uint16_t linesPerPage = std::max<uint16_t>(1, (tftHeight - contentTop - lineHeight) / lineHeight);
    size_t page = 0;
    while (true) {
        resetTftDisplay();
        tft->setTextSize(_fm);
        tft->setTextColor(FGCOLOR, BGCOLOR);
        tft->drawString(path.substring(path.lastIndexOf('/') + 1), 4, 2);
        size_t first = page * linesPerPage;
        size_t last = std::min(lines.size(), first + linesPerPage);
        for (size_t i = first; i < last; ++i) {
            tft->setCursor(4, contentTop + (i - first) * lineHeight);
            tft->print(lines[i]);
        }
        tft->drawString(
            String(ML_TEXT("Page ", "Стр. ")) + String(page + 1) + "/" +
                String((lines.size() + linesPerPage - 1) / linesPerPage) + ML_TEXT("  Back", "  Назад"),
            4,
            tftHeight - lineHeight
        );
        tft->display(false);

        resetGlobals();
        while (true) {
            if (check(NextPress) || check(DownPress)) {
                if ((page + 1) * linesPerPage < lines.size()) ++page;
                break;
            }
            if (check(PrevPress) || check(UpPress)) {
                if (page > 0) --page;
                break;
            }
            if (check(EscPress) || check(SelPress)) {
                resetTftDisplay();
                tft->display(false);
                return;
            }
#if defined(HAS_TOUCH)
            if (touchPoint.pressed) {
                touchPoint.Clear();
                resetTftDisplay();
                tft->display(false);
                return;
            }
#endif
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

static bool editTextFile(const String &path) {
    File file = SDM.open(path, FILE_READ);
    if (!file || file.isDirectory() || file.size() > 2048) {
        displayError(ML_TEXT("Text file too large to edit", "Файл слишком большой"));
        if (file) file.close();
        return false;
    }

    String content;
    content.reserve(file.size());
    while (file.available()) {
        char buffer[128];
        int count = file.readBytes(buffer, sizeof(buffer));
        if (count <= 0) break;
        content.concat(buffer, count);
    }
    file.close();

    const size_t keyboardLineCapacity = std::max<int>(32, tftWidth / LW - 2);
    const size_t editorLimit = std::min<size_t>(2048, keyboardLineCapacity * 2);
    while (content.indexOf("\r") >= 0) content.replace("\r", "");
    while (content.indexOf("\n") >= 0) content.replace("\n", " ");
    if (content.length() > editorLimit) content.remove(editorLimit);
    String edited = keyboard(content, editorLimit, ML_TEXT("Edit text:", "Правка текста"));
    if (edited == String(KEY_ESCAPE) || edited == content) return false;

    file = SDM.open(path, FILE_WRITE, true);
    if (!file) {
        displayError(ML_TEXT("Cannot write text file", "Ошибка записи текста"));
        return false;
    }
    bool ok = file.print(edited);
    file.close();
    if (!ok) displayError(ML_TEXT("Write failed", "Ошибка записи"));
    return ok;
}

static uint16_t readBmp16(File &file) {
    uint8_t bytes[2] = {0};
    if (file.read(bytes, sizeof(bytes)) != sizeof(bytes)) return 0;
    return static_cast<uint16_t>(bytes[0]) | (static_cast<uint16_t>(bytes[1]) << 8);
}

static uint32_t readBmp32(File &file) {
    uint8_t bytes[4] = {0};
    if (file.read(bytes, sizeof(bytes)) != sizeof(bytes)) return 0;
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

static void showBmpFile(const String &path) {
    File file = SDM.open(path, FILE_READ);
    if (!file || file.isDirectory()) {
        displayError(ML_TEXT("Cannot open BMP file", "Не открыть BMP"));
        return;
    }
    if (readBmp16(file) != 0x4D42) {
        file.close();
        displayError(ML_TEXT("Only BMP images are supported", "Нужен формат BMP"));
        return;
    }

    uint32_t fileSize = readBmp32(file);
    readBmp32(file); // reserved fields
    uint32_t dataOffset = readBmp32(file);
    uint32_t headerSize = readBmp32(file);
    int32_t width = static_cast<int32_t>(readBmp32(file));
    int32_t height = static_cast<int32_t>(readBmp32(file));
    uint16_t planes = readBmp16(file);
    uint16_t bits = readBmp16(file);
    uint32_t compression = readBmp32(file);
    if (fileSize == 0 || headerSize < 40 || width <= 0 || height == 0 || width > 2048 || height > 2048 ||
        planes != 1 || compression != 0 || (bits != 24 && bits != 32)) {
        file.close();
        displayError(ML_TEXT("Unsupported BMP format", "Формат BMP не поддерживается"));
        return;
    }

    bool bottomUp = height > 0;
    uint32_t sourceHeight = static_cast<uint32_t>(bottomUp ? height : -height);
    uint32_t rowBytes = ((static_cast<uint32_t>(width) * bits + 31) / 32) * 4;
    if (dataOffset >= file.size() || sourceHeight == 0 ||
        rowBytes > (file.size() - dataOffset) / sourceHeight) {
        file.close();
        displayError(ML_TEXT("Invalid BMP data", "Ошибка BMP"));
        return;
    }
    std::unique_ptr<uint8_t[]> row(new (std::nothrow) uint8_t[rowBytes]);
    if (!row) {
        file.close();
        displayError(ML_TEXT("Not enough memory for image", "Мало памяти для картинки"));
        return;
    }

    tft->fillScreen(BGCOLOR);
    uint16_t targetWidth = std::min<uint32_t>(tftWidth, width);
    uint16_t targetHeight = std::min<uint32_t>(tftHeight, sourceHeight);
    uint16_t x0 = (tftWidth - targetWidth) / 2;
    uint16_t y0 = (tftHeight - targetHeight) / 2;
    for (uint16_t y = 0; y < targetHeight; ++y) {
        uint32_t sourceY = static_cast<uint32_t>(y) * sourceHeight / targetHeight;
        uint32_t storedY = bottomUp ? sourceHeight - 1 - sourceY : sourceY;
        if (!file.seek(dataOffset + storedY * rowBytes) || file.read(row.get(), rowBytes) != rowBytes) {
            file.close();
            displayError(ML_TEXT("Image read failed", "Ошибка чтения картинки"));
            return;
        }
        for (uint16_t x = 0; x < targetWidth; ++x) {
            uint32_t sourceX = static_cast<uint32_t>(x) * width / targetWidth;
            const uint8_t *pixel = row.get() + sourceX * (bits / 8);
            uint16_t color = static_cast<uint16_t>((pixel[2] & 0xF8) << 8) |
                             static_cast<uint16_t>((pixel[1] & 0xFC) << 3) |
                             static_cast<uint16_t>(pixel[0] >> 3);
            tft->drawPixel(x0 + x, y0 + y, color);
        }
        if ((y & 7) == 0) yield();
    }
    file.close();
    tft->display(false);
    waitFileViewerExit();
}

static void openSdFile(const String &path) {
    String upper = path;
    upper.toUpperCase();
    if (upper.endsWith(".PY")) {
        std::vector<Option> actions = {
            {ML_TEXT("Run Python", "Запуск Python"), [path]() { runPythonFile(path); }},
            {ML_TEXT("View",       "Просмотр"),      [path]() { showTextFile(path); } },
            {ML_TEXT("Edit",       "Изменить"),      [path]() { editTextFile(path); } },
            {ML_TEXT("Back",       "Назад"),         []() {}                          },
        };
        loopOptions(actions);
    } else if (upper.endsWith(".ZIP")) {
        String parent = path.substring(0, path.lastIndexOf('/'));
        if (parent.isEmpty()) parent = "/";
        String sub = path;
        int dot = sub.lastIndexOf('.');
        if (dot > 0) sub = sub.substring(0, dot);
        std::vector<Option> actions = {
            {ML_TEXT("Extract to Folder", "Распаковать в папку"),
             [path, sub]() { extractZipToFolder(path, sub); }},
            {ML_TEXT("Extract Here", "Распаковать сюда"),
             [path, parent]() { extractZipToFolder(path, parent); }},
            {ML_TEXT("Back", "Назад"), []() {}},
        };
        loopOptions(actions);
    } else if (
        upper.endsWith(".TXT") || upper.endsWith(".LOG") || upper.endsWith(".MD") || upper.endsWith(".JSON")
    ) {
        std::vector<Option> actions = {
            {ML_TEXT("View", "Просмотр"), [path]() { showTextFile(path); }},
            {ML_TEXT("Edit", "Изменить"), [path]() { editTextFile(path); }},
            {ML_TEXT("Back", "Назад"),    []() {}                         },
        };
        loopOptions(actions);
    } else if (upper.endsWith(".BMP")) {
        showBmpFile(path);
    } else if (upper.endsWith(".JPG") || upper.endsWith(".JPEG")) {
        if (!showJpegFile(path)) displayError(ML_TEXT("JPEG decode failed", "Ошибка JPEG"));
    } else if (upper.endsWith(".PNG")) {
        if (!showPngFile(path)) displayError(ML_TEXT("PNG decode failed", "Ошибка PNG"));
    } else {
        displayError(ML_TEXT("No viewer for this file", "Неизвестный формат"));
    }
}

static bool isViewableSdFile(const String &extension) {
    return extension == "TXT" || extension == "LOG" || extension == "MD" || extension == "JSON" ||
           extension == "PY" || extension == "ZIP" || extension == "BMP" || extension == "JPG" ||
           extension == "JPEG" || extension == "PNG";
}

static inline void pauseSdInstallInput() {
    if (xHandle != nullptr) vTaskSuspend(xHandle);
}

static inline void resumeSdInstallInput() {
    if (xHandle != nullptr) vTaskResume(xHandle);
}

static bool favoriteActions(const String &path) {
    bool changed = false;
    String key = firmwareMetadataKey(path);
    std::vector<Option> actions = {
        {ML_TEXT("Flash & Run", "Прошить и запустить"), [path]() { updateFromSD(path); }},
        {ML_TEXT("Category", "Категория"), [&]() { firmwareAssignCategoryMenu(path); changed = true; }},
        {ML_TEXT("SVG icon", "SVG-иконка"), [key]() { firmwareChooseIcon(key); }}
    };
    if (firmwareHasIcon(key)) actions.push_back({
        ML_TEXT("Remove SVG icon", "Убрать SVG-иконку"),
        [key]() { firmwareRemoveIcon(key); }
    });
    actions.push_back({
        ML_TEXT("Remove Favorite", "Убрать из избранного"),
        [&]() {
            changed = true;
            if (!removeFavoriteBinaryPath(path)) {
                displayError(ML_TEXT("Remove failed", "Ошибка удаления"));
            }
        }
    });
    actions.push_back({ML_TEXT("Back", "Назад"), []() {}});
    loopOptions(actions, false);
    return changed;
}

static bool pickFavorite(const String &filter) {
    const bool savedBins = onlyBins;
    const String savedPath = fileToUse;
    std::vector<Option> saved;
    saved.swap(options);
    onlyBins = true;
    String path = loopSD(true);
    bool cancelled = returnToMenu || path.isEmpty();
    returnToMenu = false;
    onlyBins = savedBins;
    fileToUse = savedPath;
    saved.swap(options);
    if (cancelled) return false;
    String upper = path;
    upper.toUpperCase();
    if (!upper.endsWith(".BIN")) {
        displayError(ML_TEXT("Choose a BIN", "Выбери BIN"));
        return false;
    }
    if (!addFavoriteBinaryPath(path)) {
        displayError(ML_TEXT("Favorite not saved", "Не удалось добавить"));
        return false;
    }
    if (filter.length() && !firmwareSetCategory(path, filter))
        displayError(ML_TEXT("Category not saved", "Категория не сохранена"));
    return true;
}

void loopFavorites() {
    if (!sdcardMounted && !setupSdCard()) {
        displayError(ML_TEXT("SD unavailable", "SD недоступна"));
        return;
    }
    firmwareInvalidateIconCache();
    String filter, title;
    const int width = tftWidth, bottom = tft->height() - 38;
    const int rows = bottom >= 185 ? 5 : 3;
    const int rowH = (bottom - 34) / rows;
    const uint16_t bg = getWallpaperColor();
    size_t page = 0, pages = 1, total = 0, base = 0;
    File cursor;
    std::vector<String> cache;
    int index = -1;
    bool reload = true, full = true;
    auto scan = [&]() {
        bool ok = getFavoriteBinaryPage(base, 96, [&](const String &p) {
            return filter.isEmpty() || firmwareCategoryMatches(p, filter);
        }, cache, total, &cursor);
        pages = total ? (total - 1) / rows + 1 : 1;
        return ok;
    };
    while (!returnToMenu) {
        size_t start = page * rows;
        if (reload || start < base || std::min(start + rows, total) > base + cache.size()) {
            cursor.close();
            base = start;
            if (reload) {
                firmwareNormalizeCategoryFilter(filter);
                title = filter.isEmpty() ? ML_TEXT("All categories", "Все категории")
                      : filter == "0" ? String(ML_TEXT("No category", "Без категории")) : firmwareCategoryName(filter);
            }
            if (!scan()) {
                displayError(ML_TEXT("Cannot read /favs", "Ошибка чтения /favs"));
                break;
            }
            reload = false;
            if (page >= pages) { page = pages - 1; reload = true; continue; }
        }
        while (cursor && total <= start + rows) scan();
        if (std::min(start + rows, total) > base + cache.size()) { reload = true; continue; }
        const int count = std::min(size_t(rows), total - start);
        const int first = start - base;
        if (index >= count) index = -1;
        if (full) {
            tft->fillScreen(bg);
            tft->fillRoundRect(6, 3, width - 94, 28, 8, BGCOLOR);
            tft->setTextSize(1);
            tft->setTextColor(FGCOLOR, BGCOLOR);
            tft->drawString(title.substring(0, uiOffset(title, (width - 123) / 6)), 15, 13);
            tft->fillTriangle(width - 107, 15, width - 97, 15, width - 102, 20, FGCOLOR);
            drawStatusIcons(true);
        }
        if (!count) {
            tft->setTextSize(1);
            tft->setTextColor(FGCOLOR, bg);
            tft->drawCentreString(ML_TEXT("Tap + to add a BIN", "Нажми + для добавления BIN"), width / 2, bottom / 2, 1);
        }
        for (int i = 0; i < rows; ++i) {
            int y = 34 + i * rowH;
            if (i >= count) {
                if (count) tft->fillRect(5, y, width - 10, rowH, bg);
                continue;
            }
            const String &path = cache[first + i];
            String name = path.substring(path.lastIndexOf('/') + 1, path.length() - 4);
            const int cy = y + rowH / 2;
            tft->fillRoundRect(6, y, width - 12, rowH - 2, 7, BGCOLOR);
            if (i == index) {
                tft->drawRoundRect(6, y, width - 12, rowH - 2, 7, ALCOLOR);
                tft->drawRoundRect(7, y + 1, width - 14, rowH - 4, 6, ALCOLOR);
                tft->fillRoundRect(9, y + 6, 3, rowH - 14, 1, ALCOLOR);
            }
            tft->setTextColor(FGCOLOR, BGCOLOR);
            tft->setTextSize(1);
            if (!firmwareDrawIcon(firmwareMetadataKey(path), 24, cy, 18, FGCOLOR, BGCOLOR))
                tft->drawCentreString("BIN", 24, cy - 4, 1);
            int scale = (uiLength(name) * 12 <= width - 64 && rowH >= 24) ? 2 : 1;
            tft->setTextSize(scale);
            int limit = (width - 64) / (6 * scale);
            if (uiLength(name) > limit) name = name.substring(0, uiOffset(name, limit - 3)) + "...";
            tft->drawString(name, 43, cy - 4 * scale);
            for (int j = -1; j <= 1; ++j) tft->fillCircle(width - 19, cy + j * 5, 1, FGCOLOR);
        }
        // Five permanent hit regions. Only the two chevrons change enabled state.
        const int slot = width / 5;
        for (int i = 0; i < 5; ++i) {
            const int x = i * slot + slot / 2, y = bottom + 18;
            const bool enabled = !(i == 1 && !page) && !(i == 3 && page + 1 == pages);
            uint16_t ink = enabled ? FGCOLOR : DARKGREY;
            if (i == 2) {
                tft->fillRect(i * slot, bottom, slot, 36, bg);
                tft->setTextColor(ink, bg);
                tft->setTextSize(1);
                tft->drawCentreString(String(page + 1) + "/" + (cursor ? String("...") : String(pages)), x, y - 4, 1);
                continue;
            }
            tft->fillRoundRect(x - 21, y - 14, 42, 28, 8, BGCOLOR);
            if (i == 4) {
                tft->fillRect(x - 7, y - 1, 15, 3, ink);
                tft->fillRect(x - 1, y - 7, 3, 15, ink);
            } else {
                int d = i == 3 ? 1 : -1;
                for (int k = 0; k < 2; ++k) {
                    tft->drawLine(x + 3*d + k, y, x - 3*d + k, y - 6, ink);
                    tft->drawLine(x + 3*d + k, y, x - 3*d + k, y + 6, ink);
                }
                if (!i) tft->fillRect(x - 3, y - 1, 13, 3, ink);
            }
        }
        tft->display(false);
        full = false;
        int action = -1;
        uint32_t lastStatus = launcherMillis();
        while (action < 0 && !returnToMenu) {
            if (touchPoint.pressed) {
                const int x = touchPoint.x, y = touchPoint.y;
                touchPoint.Clear();
                // Consume the generic footer/escape mapping for this same touch.
                PrevPress = NextPress = SelPress = EscPress = false;
                if (y < 33 && x < width - 85) action = 5;
                else if (y >= bottom) {
                    int hit = x * 5 / width;
                    if (hit != 2 && hit < 5) action = hit;
                } else if (y >= 34 && (y - 34) / rowH < count) {
                    int tapped = (y - 34) / rowH;
                    action = tapped == index ? 6 : 7;
                    index = tapped;
                }
            } else if (check(EscPress) || check(webEscPress)) action = 0;
            else if (check(PrevPress)) action = 1;
            else if (check(NextPress)) action = 3;
            else if (check(SelPress)) { if (index < 0 && count) { index = 0; action = 7; } else action = count ? 6 : 4; }
            if ((action == 1 && !page) || (action == 3 && page + 1 >= pages)) action = -1;
            if (launcherMillis() - lastStatus >= 3000) {
                lastStatus = launcherMillis();
                if (drawStatusIcons(false)) tft->display(false);
            }
            if (cursor && action < 0 && !touchPoint.pressed) {
                scan();
                if (!cursor) {
                    tft->fillRect(2 * slot, bottom, slot, 36, bg);
                    tft->setTextSize(1);
                    tft->setTextColor(FGCOLOR, bg);
                    tft->drawCentreString(String(page + 1) + "/" + String(pages), width / 2, bottom + 14, 1);
                    tft->display(false);
                }
            }
            vTaskDelay(pdMS_TO_TICKS(15));
        }
        if (action <= 0) break;
        if (action == 7) continue;
        if (action == 1 || action == 3) {
            if (action == 1) --page; else ++page;
            index = -1;
            continue;
        }
        full = true;
        if (action == 4) reload = pickFavorite(filter);
        if (action == 5 && firmwareChooseCategoryFilter(filter)) { page = 0; index = -1; reload = true; }
        if (action == 6 && count) reload = favoriteActions(cache[first + index]);
        index = -1;
        if (reload) cursor.close();
    }
    returnToMenu = false;
}

bool setupSdCard() {
#if defined(DISABLE_SDCARD_ICON)
    // Device doesn't have SDCArd, so it may make things faster!
    sdcardMounted = false;
    return false;
#endif

#if !defined(SDM_SD)
    if (sdcardMounted) return true;
    bool OnebitMode = true; // default to one bit mode
#if defined(USE_SD_MMC) && defined(PIN_SD_CLK) && defined(PIN_SD_CMD) && defined(PIN_SD_D0)
#if defined(SD_MMC_4BIT) && defined(PIN_SD_D1) && defined(PIN_SD_D2) && defined(PIN_SD_D3)
    SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0, PIN_SD_D1, PIN_SD_D2, PIN_SD_D3);
    OnebitMode = false;
#else
    SD_MMC.setPins(PIN_SD_CLK, PIN_SD_CMD, PIN_SD_D0);
#endif
    vTaskDelay(pdTICKS_TO_MS(10));
#else
#endif
    if (!SD_MMC.begin("/sdcard", OnebitMode, false)) // One bit mode, don't auto-format
#elif defined(HEADLESS)
    if (_sck == 0 && _miso == 0 && _mosi == 0 && _cs == 0) {
        launcherConsolePrintln("SdCard pins not set");
        return false;
    }

    sdcardSPI.begin(_sck, _miso, _mosi, _cs); // start SPI communications
    vTaskDelay(pdTICKS_TO_MS(10));
    if (!SDM.begin(_cs, sdcardSPI))
#else
    const bool sdOnTftBus = (_mosi == displayConfig.mosi && displayConfig.mosi >= 0);
    if (!sdOnTftBus) {
        sdcardSPI.begin(_sck, _miso, _mosi, _cs);
        vTaskDelay(pdTICKS_TO_MS(10));
    }
    if (sdOnTftBus ? !SDM.begin(_cs) : !SDM.begin(_cs, sdcardSPI))
#endif
    {
        // sdcardSPI.end(); // Closes SPI connections and release pin header.
        launcherConsolePrintln("Failed to mount SDCARD");
        sdcardMounted = false;
        return false;
    } else {
        ML_TRACE("SDCARD mounted successfully\n");
        sdcardMounted = true;
        return true;
    }
}

/***************************************************************************************
** Function name: deleteFromSd
** Description:   delete file or folder
***************************************************************************************/
bool deleteFromSd(const String &path) {
    File dir = SDM.open(path);
    if (!dir.isDirectory()) { return SDM.remove(path.c_str()); }

    dir.rewindDirectory();
    bool success = true;

    bool isDir;
    String fullPath = dir.getNextFileName(&isDir);
    while (fullPath != "") {
        if (isDir) {
            success &= deleteFromSd(fullPath);
        } else {
            success &= SDM.remove(fullPath.c_str());
        }
        yield(); // large folders can take long enough to trip the task watchdog
        fullPath = dir.getNextFileName(&isDir);
    }

    dir.close();
    // Apaga a própria pasta depois de apagar seu conteúdo
    success &= SDM.rmdir(path.c_str());
    return success;
}

/***************************************************************************************
** Function name: renameFile
** Description:   rename file or folder
***************************************************************************************/
bool renameFile(const String &path, const String &filename) {
    String newName = keyboard(filename, 76, ML_TEXT("Type the new Name:", "Новое имя"));
    if (newName == "" || newName == String(KEY_ESCAPE) || newName == filename) { return false; }
    if (!setupSdCard()) {
        // Serial.println("Falha ao inicializar o cartão SD");
        return false;
    }

    // Rename the file of folder
    if (SDM.rename(path, path.substring(0, path.lastIndexOf('/')) + "/" + newName)) {
        // Serial.println("Renamed from " + filename + " to " + newName);
        return true;
    } else {
        // Serial.println("Fail on rename.");
        return false;
    }
}

/***************************************************************************************
** Function name: copyFile
** Description:   copy file address to memory
***************************************************************************************/
bool copyFile(const String &path) {
    if (!setupSdCard()) {
        // Serial.println("Fail to start SDCard");
        return false;
    }
    File file = SDM.open(path, FILE_READ);
    if (file && !file.isDirectory()) {
        fileToCopy = path;
        file.close();
        return true;
    } else {
        displayError(ML_TEXT("Cannot copy Folder", "Нельзя копировать папку"));
        file.close();
        return false;
    }
}

/***************************************************************************************
** Function name: pasteFile
** Description:   paste file to new folder
***************************************************************************************/
bool pasteFile(const String &path) {
    // Tamanho do buffer para leitura/escrita
    const size_t bufferSize = 2048 * 2; // Ajuste conforme necessário para otimizar a performance
    uint8_t buffer[bufferSize];

    // Abrir o arquivo original
    File sourceFile = SDM.open(fileToCopy, FILE_READ);
    if (!sourceFile) {
        // Serial.println("Falha ao abrir o arquivo original para leitura");
        return false;
    }

    String target = (path == "/" ? String("") : path) + fileToCopy.substring(fileToCopy.lastIndexOf('/'));
    if (SDM.exists(target)) {
        displayError(ML_TEXT("File exists", "Файл уже есть"));
        return false;
    }
    File destFile = SDM.open(target, FILE_WRITE, true);
    if (!destFile) {
        // Serial.println("Falha ao criar o arquivo de destino");
        sourceFile.close();
        return false;
    }

    // Ler dados do arquivo original e escrever no arquivo de destino
    size_t bytesRead;
    size_t tot = sourceFile.size();
    size_t prog = 0;
    int lastAngle = -1;
    // tft->drawRect(5,tftHeight-12, (tftWidth-10), 9, FGCOLOR);
    while ((bytesRead = sourceFile.read(buffer, bufferSize)) > 0) {
        if (bytesRead > bufferSize || destFile.write(buffer, bytesRead) != bytesRead) {
            // Serial.println("Falha ao escrever no arquivo de destino");
            sourceFile.close();
            destFile.close();
            SDM.remove(target);
            return false;
        } else {
            prog += bytesRead;
            float rad = (tot > 0) ? (360.0f * prog / tot) : 0.0f;
            if (int(rad) == lastAngle) continue;
            lastAngle = int(rad);
            tft->drawArc(
                tftWidth / 2, tftHeight / 2, tftHeight / 4, tftHeight / 5, 0, lastAngle, ALCOLOR, BGCOLOR
            );
            // tft->fillRect(7,tftHeight-10, (tftWidth-14)*prog/tot, 5, FGCOLOR);
        }
    }

    // Fechar ambos os arquivos
    sourceFile.close();
    destFile.close();
    if (prog != tot) {
        SDM.remove(target);
        return false;
    }
    return true;
}

/***************************************************************************************
** Function name: createFolder
** Description:   create new folder
***************************************************************************************/
bool createFolder(String path) {
    String foldername = keyboard("", 76, ML_TEXT("Folder Name: ", "Имя папки"));
    if (foldername == "" || foldername == String(KEY_ESCAPE)) { return false; }
    if (!setupSdCard()) {
        // Serial.println("Fail to start SDCard");
        return false;
    }
    if (path != "/") path += "/";
    if (!SDM.mkdir(path + foldername)) {
        displayError(ML_TEXT("Couldn't create folder", "Не удалось создать папку"));
        return false;
    }
    return true;
}

/***************************************************************************************
** Function name: sortList
** Description:   sort files/folders by name
***************************************************************************************/
bool sortList(const Option &a, const Option &b) {
    const uint16_t _folderColor = uint16_t(FGCOLOR - 0x1111);
    bool _a = (a.color == _folderColor); // is folder
    bool _b = (b.color == _folderColor); // is folder
    if (_a != _b) {
        return _a > _b; // true if a is a folder and b is not
    }
    // Order items alphabetically
    String fa = a.label;
    fa.toUpperCase();
    String fb = b.label;
    fb.toUpperCase();
    return fa < fb;
}

/***************************************************************************************
** Function name: readFs
** Description:   read files/folders from a folder
***************************************************************************************/
void readFs(String &folder, std::vector<Option> &opt) {
    // function using loopOptions
    opt.clear();
    if (!setupSdCard()) {
        // Serial.println("Falha ao iniciar o cartão SD");
        displayError(ML_TEXT("SD not found or not formatted in FAT32", "Нужна SD-карта FAT32"));
        return; // Retornar imediatamente em caso de falha
    }
    File root = SDM.open(folder);
    if (!root || !root.isDirectory()) {
        displayError(ML_TEXT("Fail open root", "Не удалось открыть папку"));
        SDM.end();
        sdcardMounted = false;
        return; // Retornar imediatamente se não for possível abrir o diretório
    }

    while (true) {
        bool isDir;
        String fullPath = root.getNextFileName(&isDir);
        String nameOnly = fullPath.substring(fullPath.lastIndexOf("/") + 1);
        if (fullPath == "") { break; }
        // Serial.printf("Path: %s (isDir: %d)\n", fullPath.c_str(), isDir);

        uint16_t color = FGCOLOR - 0x1111;

        if (noDotFiles && nameOnly.startsWith(".")) { continue; }

        if (!isDir) {
            int dotIndex = nameOnly.lastIndexOf(".");
            String ext = dotIndex >= 0 ? nameOnly.substring(dotIndex + 1) : "";
            ext.toUpperCase();
            if (onlyBins && !ext.equals("BIN") && !isViewableSdFile(ext)) { continue; }
            color = FGCOLOR;
        } else {
            nameOnly = "/" + nameOnly; // add / before folder name
        }
        opt.push_back({nameOnly, [fullPath]() { fileToUse = fullPath; }, color});
    }
    root.close();
    std::sort(opt.begin(), opt.end(), sortList);
    opt.push_back({ML_TEXT("> Back", "> Назад"), [&]() { fileToUse = ""; }, ALCOLOR});
}
#if defined(HAS_KEYBOARD)
#ifndef RESERVED_NAV_KEYS
#define RESERVED_NAV_KEYS ""
#endif
static bool isReservedBindKey(char c) {
    for (const char *p = RESERVED_NAV_KEYS; *p; ++p) {
        if (*p == c) return true;
    }
    return false;
}

static bool captureBindKey(char &outKey) {
    displayRedStripe("Press a key to bind...");
    while (true) {
        keyStroke key = _getKeyPress();
        if (key.pressed) {
            if (key.exit_key) return false;
            if (!key.enter && !key.word.empty()) {
                char candidate = key.word[0];
                if (candidate >= 'A' && candidate <= 'Z') candidate += ('a' - 'A');
                if (isReservedBindKey(candidate)) {
                    displayRedStripe("Key reserved for navigation");
                    continue;
                }
                outKey = candidate;
                return true;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void bindFileToKeyMenu(const String &path) {
    char keyChar = 0;
    if (!captureBindKey(keyChar)) return;
    String key = String(keyChar);
    setKeyBinding(key, path);
    displayMsg(String("'") + key + "' bound");
}
#endif

/*********************************************************************
**  Function: loopSD
**  Where you choose what to do wuth your SD Files
**********************************************************************/
String loopSD(bool filePicker) {
    RAM_LOG(filePicker ? "loopSD-picker-start" : "loopSD-start");
    // Function using loopOptions to store and handle files
    returnToMenu = false;
    fileToUse = ""; // resets global variable
    int index = 0;
    int Menuindex = 0;
    String Folder = lastSdFolder;
    String _Folder = ""; // Check if Folder changed
    String PreFolder = "/";
    bool isFolder = false;
    bool isOperator = false;
    bool LongPressDetected = false;
    bool read_fs = true;
    bool bkf = false;
RESTART:
    if (_Folder != Folder || read_fs) {
        RAM_LOG("loopSD-before-readFs");
        readFs(Folder, options);
        RAM_LOG("loopSD-after-readFs");
        if (options.size() == 0) {
            lastSdFolder = Folder;
            return ""; // Failed reading SD card.
        }
        _Folder = Folder;
        if (sdFolderSelectionPath.isEmpty()) {
            index = 0;
        } else {
            String selectedName = sdFolderSelectionPath.substring(sdFolderSelectionPath.lastIndexOf('/') + 1);
            index = 0;
            for (size_t optionIndex = 0; optionIndex < options.size(); ++optionIndex) {
                if (options[optionIndex].label == selectedName ||
                    options[optionIndex].label == "/" + selectedName) {
                    index = static_cast<int>(optionIndex);
                    break;
                }
            }
            sdFolderSelectionPath = "";
        }
        bkf = false;
        read_fs = false;
    }
    String selectedEntryLabel;
    index = loopOptions(options, false, FGCOLOR, BGCOLOR, false, index);
    // First Exit
    if (index < 0) goto BACK_FOLDER;
    selectedEntryLabel = options[index].label;
    // Check if it is Folder or operator (> Back)
    if (options[index].color == uint16_t(FGCOLOR - 0x1111)) isFolder = true;
    else isFolder = false;
    if (options[index].color == uint16_t(ALCOLOR)) isOperator = true;
    else isOperator = false;
    if (filePicker && !isFolder && !isOperator) return fileToUse;

    // Long Press Detection
    LongPressDetected = false;

    {
        const uint32_t holdThreshold = 300; // ms the select input must stay engaged
        LongPress = true;                   // tells InputHandler to report the held state
        LongPressTmp = launcherMillis();
        // Seed it as held: loopOptions consumed the press to get here, so nothing has
        // re-asserted the flag yet. From here on the input side owns the value -- it clears
        // every cycle and only comes back while the input is genuinely still engaged.
        launcherInputLock();
        SelPress = true;
        launcherInputUnlock();

        bool stillHeld = true;
        while (stillHeld && launcherMillis() - LongPressTmp < holdThreshold) {
            check(AnyKeyPress); // keeps the input task on its fast polling cadence
            vTaskDelay(20 / portTICK_PERIOD_MS);
            stillHeld = launcherSelectHeld();
        }
        LongPressDetected = stillHeld;
        LongPress = false;
        resetGlobals(); // drop the seeded flag and anything the polling raised
    }

    // Menu for if it is a Folder
    if (isFolder) {
        // Short press on folder opens the folder
        if (!LongPressDetected) {
            PreFolder = Folder;
            Folder = fileToUse;
            ML_TRACE(
                "Going : Folder    = %s\nPreFolder = %s\n", Folder.c_str(), PreFolder.c_str()
            );
            goto RESTART;
        }

        std::vector<Option> opt = {
            {ML_TEXT("Download URL",     "Скачать по ссылке"), [=]() { downloadFileFromUrlPrompt(fileToUse); }       },
            {ML_TEXT("New Folder",       "Новая папка"),       [=]() { createFolder(Folder); }                       },
            {ML_TEXT("Compress to .zip", "Сжать в ZIP"),
             [=]() { compressPathToZip(fileToUse, fileToUse + ".zip"); }                                             },
            {ML_TEXT("Rename",           "Переименовать"),     [=]() { renameFile(fileToUse, options[index].label); }},
            {ML_TEXT("Delete",           "Удалить"),           [=]() { deleteFromSd(fileToUse); }                    },
            {ML_TEXT("Main Menu",        "Главное меню"),      [=]() { returnToMenu = true; }                        },
        };
        Menuindex = loopOptions(opt);
        // Menu for if it is an Operator
    } else if (isOperator) {
        if (LongPressDetected) {
            bkf = false;
            std::vector<Option> opt = {
                {ML_TEXT("Download URL", "Скачать по ссылке"), [=]() { downloadFileFromUrlPrompt(Folder); }},
                {ML_TEXT("New Folder",   "Новая папка"),       [=]() { createFolder(Folder); }             },
            };
            if (fileToCopy != "") opt.push_back({ML_TEXT("Paste", "Вставить"), [=]() { pasteFile(Folder); }});
            opt.push_back({ML_TEXT("Main Menu", "Главное меню"), [=]() { returnToMenu = true; }});
            Menuindex = loopOptions(opt);
        }
        if (bkf || fileToUse == "") {
        BACK_FOLDER:
            sdFolderSelectionPath = Folder;
            Folder = PreFolder;
            if (PreFolder != "/") PreFolder = PreFolder.substring(0, PreFolder.lastIndexOf('/'));
            if (PreFolder == "") PreFolder = "/";
            if (_Folder == PreFolder) returnToMenu = true;
            ML_TRACE(
                "Backing: Folder    = %s\nPreFolder = %s\n", Folder.c_str(), PreFolder.c_str()
            );
        }
    } else {
        std::vector<Option> opt = {
            {ML_TEXT("Open",         "Открыть"),           [=]() { openSdFile(fileToUse); }                      },
            {ML_TEXT("Download URL", "Скачать по ссылке"), [=]() { downloadFileFromUrlPrompt(Folder); }          },
            {ML_TEXT("New Folder",   "Новая папка"),       [=]() { createFolder(Folder); }                       },
            {ML_TEXT("Rename",       "Переименовать"),     [=]() { renameFile(fileToUse, options[index].label); }},
            {ML_TEXT("Copy",         "Копировать"),        [=]() { copyFile(fileToUse); }                        },
        };
        String upperFile = fileToUse;
        upperFile.toUpperCase();
        if (upperFile.endsWith(".BIN")) {
            opt.insert(opt.begin(), {ML_TEXT("Install", "Прошить"), [=]() { updateFromSD(fileToUse); }});
            if (isFavoriteBinaryPath(fileToUse)) {
                opt.push_back({ML_TEXT("Remove Favorite", "Убрать из избранного"), [=]() {
                                   removeFavoriteBinaryPath(fileToUse);
                               }});
            } else {
                opt.insert(opt.begin() + 1, {ML_TEXT("Add to Favorites", "В избранное"), [=]() {
                                   addFavoriteBinaryPath(fileToUse);
                               }});
            }
        }
        if (upperFile.endsWith(".PY")) {
            opt.insert(opt.begin() + 1, {ML_TEXT("Run Python", "Запуск Python"), [=]() {
                                             runPythonFile(fileToUse);
                                         }});
        }
        if (upperFile.endsWith(".ZIP")) {
            opt.insert(opt.begin() + 1, {ML_TEXT("Extract Here", "Распаковать сюда"), [=]() {
                                             extractZipToFolder(fileToUse, Folder);
                                         }});
        } else {
            opt.push_back({ML_TEXT("Compress to .zip", "Сжать в ZIP"), [=]() {
                               compressPathToZip(fileToUse, fileToUse + ".zip");
                           }});
        }
#if defined(HAS_KEYBOARD)
        {
            if (upperFile.endsWith(".BIN")) {
                opt.insert(opt.begin() + 1, {ML_TEXT("Bind to key", "Назначить клавишу"), [=]() {
                                                 bindFileToKeyMenu(fileToUse);
                                             }});
            }
        }
#endif
        if (upperFile.endsWith(".BIN")) {
            String updateLabel = sdFirmwareUpdateTarget(fileToUse);
            if (!updateLabel.isEmpty()) {
                // Right after "Install", never first: an accidental OK must not overwrite an app.
                opt.insert(
                    opt.begin() + 1,
                    {ML_TEXT("Update ", "Обновить ") + launcherAppDisplayNameForLabel(updateLabel.c_str()),
                     [=]() { updateFromSD(fileToUse, updateLabel); }}
                );
            }
        }
        if (fileToCopy != "") opt.push_back({ML_TEXT("Paste", "Вставить"), [=]() { pasteFile(Folder); }});
        opt.push_back({ML_TEXT("Delete", "Удалить"), [=]() { deleteFromSd(fileToUse); }});
        opt.push_back({ML_TEXT("Main Menu", "Главное меню"), [=]() { returnToMenu = true; }});
        Menuindex = loopOptions(opt);
    }
    if (Menuindex >= 0) {
        if (!isFolder && !isOperator) sdFolderSelectionPath = selectedEntryLabel;
        read_fs = true;
    }
    if (!returnToMenu) goto RESTART;
    // Free the memory
    lastSdFolder = Folder;
    options.clear();
    tft->fillScreen(BGCOLOR);
    return fileToUse;
}

static String installedAppNameFromPath(const String &path) { return launcherInstallAppDisplayName(path); }

static bool flashRawFromSd(
    File &file, uint32_t sourceOffset, size_t imageSize, const LauncherPartitionEntry &target, bool appImage
) {
    if (!file.seek(sourceOffset)) {
        ML_TRACE(
            "flashRawFromSd: initial seek to 0x%08X failed, retrying\n", (unsigned)sourceOffset
        );
        return false;
    }
    progressHandler(0, imageSize);
    if (!launcherRawUpdateBegin(target.offset, target.size, imageSize, appImage)) {
        ML_TRACE(
            "flashRawFromSd: launcherRawUpdateBegin failed target=0x%08X/0x%08X image=0x%08X (%s)\n",
            (unsigned)target.offset,
            (unsigned)target.size,
            (unsigned)imageSize,
            launcherUpdateLastErrorName()
        );
        return false;
    }

    constexpr size_t bufferSize = 4096;
    std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[bufferSize]);
    if (!buf) {
        launcherRawUpdateEnd();
        return false;
    }

    size_t written = 0;
    while (written < imageSize) {
        size_t toRead = min(bufferSize, imageSize - written);
        int bytesRead = file.readBytes(reinterpret_cast<char *>(buf.get()), toRead);
        if (bytesRead <= 0) {
            launcherDelayMs(20);
            if (!file.seek(sourceOffset + written)) {
                ML_TRACE(
                    "SD read failed at offset 0x%08X (re-seek failed)\n", (unsigned)(sourceOffset + written)
                );
                launcherRawUpdateEnd();
                return false;
            }
            bytesRead = file.readBytes(reinterpret_cast<char *>(buf.get()), toRead);
        }
        if (bytesRead <= 0) {
            ML_TRACE("SD read failed at offset 0x%08X\n", (unsigned)(sourceOffset + written));
            launcherRawUpdateEnd();
            return false;
        }
        if (launcherRawUpdateWrite(buf.get(), bytesRead) != static_cast<size_t>(bytesRead)) {
            ML_TRACE(
                "Flash write failed at partition offset 0x%08X (%s)\n",
                (unsigned)written,
                launcherUpdateLastErrorName()
            );
            launcherRawUpdateEnd();
            return false;
        }
        written += bytesRead;
        progressHandler(written, imageSize);
        launcherDelayMs(1);
    }
    if (!launcherRawUpdateEnd()) {
        ML_TRACE(
            "flashRawFromSd: launcherRawUpdateEnd failed (%s)\n", launcherUpdateLastErrorName()
        );
        return false;
    }

    if (!appImage) {
        String patchError;
        if (!launcherPatchReducedLittlefsSuperblocks(target, &patchError)) {
            ML_TRACE(
                "LittleFS patch failed after SD copy label=%s offset=0x%08X size=0x%08X: %s\n",
                target.label,
                target.offset,
                target.size,
                patchError.c_str()
            );
            return false;
        }
    }

    return true;
}

static bool readSdBytes(File &file, uint32_t offset, void *buffer, size_t len) {
    if (!file.seek(offset)) return false;
    return file.readBytes(reinterpret_cast<char *>(buffer), len) == len;
}

static uint32_t readLe32(const uint8_t *bytes) {
    return static_cast<uint32_t>(bytes[0]) | (static_cast<uint32_t>(bytes[1]) << 8) |
           (static_cast<uint32_t>(bytes[2]) << 16) | (static_cast<uint32_t>(bytes[3]) << 24);
}

static String readPartitionLabel(const uint8_t *entry) {
    char label[17] = {0};
    memcpy(label, entry + 12, 16);
    label[16] = '\0';
    return String(label);
}

static uint32_t
boundedSdPartitionPayload(File &file, uint32_t offset, uint32_t declaredSize, uint32_t maxSize) {
    if (offset == 0 || file.size() <= offset || declaredSize == 0) return 0;
    uint32_t availableSize = file.size() - offset;
    return launcherPartitionBoundedPayloadSize(declaredSize, 0, maxSize, availableSize);
}

// A partition table entry can be present without actually carrying payload (e.g. the
// image was built with an empty/erased data partition). Treat it as empty when its
// first bytes are all-0xFF or all-0x00, so callers don't size/copy for data that isn't there.
static bool sdPartitionIsEmpty(File &file, uint32_t offset) {
    if (offset == 0 || file.size() <= offset) return true;
    uint8_t buffer[16];
    uint32_t len = std::min<uint32_t>(sizeof(buffer), file.size() - offset);
    if (!readSdBytes(file, offset, buffer, len)) return true;
    bool allFF = true, allZero = true;
    for (uint32_t i = 0; i < len; ++i) {
        if (buffer[i] != 0xFF) allFF = false;
        if (buffer[i] != 0x00) allZero = false;
    }
    return allFF || allZero;
}

static bool measureSdEspImage(File &file, uint32_t imageOffset, uint32_t &imageSize) {
    esp_image_header_t header;
    if (!readSdBytes(file, imageOffset, &header, sizeof(header))) return false;
#if defined(CYD)
    if (header.chip_id != ESP_CHIP_ID_ESP32) return false;
#endif
    if (header.magic != ESP_IMAGE_HEADER_MAGIC || header.segment_count == 0 ||
        header.segment_count > ESP_IMAGE_MAX_SEGMENTS) {
        return false;
    }

    uint32_t cursor = imageOffset + sizeof(header);
    const uint32_t fileSize = file.size();
    if (cursor > fileSize) return false;

    for (uint8_t i = 0; i < header.segment_count; ++i) {
        uint8_t segmentHeader[sizeof(esp_image_segment_header_t)];
        if (!readSdBytes(file, cursor, segmentHeader, sizeof(segmentHeader))) return false;
        const uint32_t segmentSize = readLe32(segmentHeader + 4);
        cursor += sizeof(segmentHeader);
        if (segmentSize > fileSize || cursor > fileSize - segmentSize) return false;
        cursor += segmentSize;
    }

    // Checksum is the last byte of a padded 16-byte block.
    if (cursor > UINT32_MAX - 64) return false;
    uint32_t end = launcherAlignUp(cursor + 1, 16);
    if (header.hash_appended) end += ESP_IMAGE_HASH_LEN;

    if (end <= imageOffset || end > fileSize) return false;

    imageSize = end - imageOffset;
    return true;
}

// The new app boots from a fresh OTA slot. Its normal partitionCrawler()
// migrates the verified image into test only after a successful boot.
void stageLauncherUpdate(const String &path) {
    File file = SDM.open(path);
    LauncherPartitionTable table;
    LauncherPartitionEntry slot;
    const auto *running = esp_ota_get_running_partition();
    if (!file || !running || running->subtype != ESP_PARTITION_SUBTYPE_APP_TEST ||
        running->address != 0x10000 || file.size() <= 0x10000 ||
        file.size() - 0x10000 > running->size || !launcherPartitionReadCurrent(table)) {
        resetGlobals();
        displayError(ML_TEXT("Incompatible launcher", "Несовместимая разметка"), true);
        return;
    }
    const size_t size = file.size() - 0x10000;
    if (launcherPartitionFindByLabel(table, "ml_stage") ||
        !launcherPartitionCreateOtaApp(table, size, "ml_stage", &slot) ||
        !launcherPartitionValidate(table) ||
        slot.subtype != ESP_PARTITION_SUBTYPE_APP_OTA_0 + launcherPartitionCountOtaApps(table) - 1) {
        resetGlobals();
        displayError(ML_TEXT("OTA slot unavailable. Use USB", "Нет раздела OTA. Обнови по USB"), true);
        return;
    }
    prog_handler = 0;
    displayRedStripe(ML_TEXT("Keep power connected", "Не отключай питание"));
    if (!flashRawFromSd(file, 0x10000, size, slot, true) ||
        !launcherPartitionWriteGeneratedTable(table) ||
        !launcherPartitionSetOtaBoot(table, slot.subtype)) {
        resetGlobals();
        displayError(ML_TEXT("OTA staging failed", "Ошибка подготовки OTA"), true);
        return;
    }
    file.close();
    SDM.remove(path);
    releaseHeapObjectsAndReboot();
}

static uint32_t effectiveSdAppSize(File &file, uint32_t appOffset, uint32_t fallbackSize) {
    uint32_t measuredSize = 0;
    if (measureSdEspImage(file, appOffset, measuredSize)) {
        if (fallbackSize == 0 || measuredSize < fallbackSize) {
            ML_TRACE(
                "Measured SD app image at 0x%06X: 0x%06X (%u bytes), fallback was 0x%06X\n",
                appOffset,
                measuredSize,
                measuredSize,
                fallbackSize
            );
            return measuredSize;
        }
    }
#ifdef CYD
    if (!measuredSize || measuredSize > fallbackSize) return 0;
#endif
    return fallbackSize;
}

static bool installFromSdDynamic(
    File &file, const String &path, uint32_t appSize, uint32_t appOffset,
    std::vector<LauncherInstallDataPartition> &dataPartitions, const String &updateLabel
) {
    String error;
    LauncherPartitionTable table;
    if (!launcherPartitionReadCurrent(table, &error)) {
        displayError(error.length() ? error : ML_TEXT("Partition read failed", "Ошибка чтения раздела"));
        return false;
    }

    if (appOffset >= file.size() || appSize < sizeof(esp_image_header_t) ||
        appSize > file.size() - appOffset || !file.seek(appOffset) || file.read() != ESP_IMAGE_HEADER_MAGIC) {
        displayError(ML_TEXT("Invalid app image", "Неверная прошивка"));
        return false;
    }

    LauncherPartitionEntry appEntry;
    // "Update <app>": the app being replaced may come from another file (other appNum).
    String oldAppNum = updateLabel.isEmpty() ? "" : launcherAppNumForLabel(updateLabel.c_str());

    if (updateLabel.isEmpty()
            ? !launcherSelectInstallLayout(
                  table,
                  appSize,
                  launcherPartitionNextAppLabel(table, installedAppNameFromPath(path)),
                  dataPartitions,
                  appEntry,
                  error
              )
            : !launcherSelectUpdateLayout(table, appSize, updateLabel, dataPartitions, appEntry, error)) {
        ML_TRACE("SD install layout failed: %s\n", error.c_str());
        displayError(error.length() ? error : ML_TEXT("No install space", "Не хватает места"));
        return false;
    }
    if (!launcherPartitionValidate(table, &error)) {
        displayError(error.length() ? error : ML_TEXT("Invalid table", "Ошибка разметки"));
        return false;
    }

    bool shouldRestore = false;
    BackupInstallInfo prevInstall = launcherInstallPreviousBackup(path, oldAppNum);
    if (!prevInstall.appNum.isEmpty()) {
        std::vector<String> restorable;
        for (const auto &bp : prevInstall.partitions) {
            if (!bp.lastBackupPath.isEmpty() && SDM.exists(bp.lastBackupPath)) restorable.push_back(bp.label);
        }
        if (!restorable.empty()) {
            if (autoBackup) {
                int choice = -1;
                std::vector<Option> opts = {
                    {ML_TEXT("Restore Data",  "Вернуть данные"),   [&]() { choice = 0; }},
                    {ML_TEXT("Fresh Install", "Чистая установка"), [&]() { choice = 1; }},
                };
                displayRedStripe(ML_TEXT("Previous backup found. Restore?", "Нашлась копия. Восстановить?"));
                loopOptions(opts);
                shouldRestore = (choice == 0);
            } else {
                shouldRestore = true;
            }
        }
    }

    pauseSdInstallInput();
    bool success = false;
    prog_handler = 0;
    if (!updateLabel.isEmpty() && !launcherApplyUpdateLayoutMoves(table, appEntry, error)) {
        displayError(error.length() ? error : ML_TEXT("Move failed", "Ошибка переноса"));
        goto DONE;
    }
    if (!flashRawFromSd(file, appOffset, appSize, appEntry, true)) {
        displayError(String("APP: ") + launcherUpdateLastErrorName());
        goto DONE;
    }

    for (const auto &dp : dataPartitions) {
        if (!dp.hasEntry || dp.copySize == 0) continue;
        if (shouldRestore) {
            bool willRestore = false;
            for (const auto &bp : prevInstall.partitions) {
                if (bp.label == dp.label && !bp.lastBackupPath.isEmpty() && SDM.exists(bp.lastBackupPath)) {
                    willRestore = true;
                    break;
                }
            }
            if (willRestore) continue;
        }
        const char *typeStr = dp.subtype == 0x81 ? "FAT" : dp.subtype == 0x83 ? "LittleFS" : "SPIFFS";
        displayRedStripe(String("Installing ") + typeStr);
        prog_handler = 1;
        const uint32_t copySize = dp.copySize > dp.entry.size ? dp.entry.size : dp.copySize;
        if (!flashRawFromSd(file, dp.sourceOffset, copySize, dp.entry, false)) {
            displayError(String(typeStr) + ": " + launcherUpdateLastErrorName());
            goto DONE;
        }
    }

    displayRedStripe(ML_TEXT("Writing table", "Запись таблицы"));
    if (!launcherPartitionWriteGeneratedTable(table, &error)) {
        displayError(error.length() ? error : ML_TEXT("Table failed", "Ошибка таблицы"));
        goto DONE;
    }

    displayRedStripe(ML_TEXT("Setting boot", "Настройка запуска"));
    if (!launcherPartitionSetOtaBoot(table, appEntry.subtype, &error)) {
        displayError(error.length() ? error : ML_TEXT("Boot failed", "Сбой запуска"));
        goto DONE;
    }

    if (shouldRestore) {
        for (const auto &bp : prevInstall.partitions) {
            if (!bp.lastBackupPath.isEmpty() && SDM.exists(bp.lastBackupPath)) {
                // Prefer direct write using the freshly written partition table entry,
                // since the IDF partition cache still reflects the old table.
                bool restored = false;
                for (const auto &dp : dataPartitions) {
                    if (dp.label == bp.label && dp.hasEntry) {
                        restored = restorePartitionFromBackupDirect(
                            bp.label.c_str(), bp.lastBackupPath.c_str(), dp.entry.offset, dp.entry.size
                        );
                        break;
                    }
                }
                if (!restored) {
                    restored = restorePartitionFromBackup(bp.label.c_str(), bp.lastBackupPath.c_str());
                }
                if (!restored) { log_w("[Restore] Failed: %s", bp.label.c_str()); }
            }
        }
    }

    {
        std::vector<String> fatLabels;
        String registeredSpiffsLabel;
        for (const auto &dp : dataPartitions) {
            if (!dp.hasEntry) continue;
            if (dp.subtype == 0x81) fatLabels.push_back(dp.label);
            else registeredSpiffsLabel = dp.label;
        }
        launcherSaveInstalledAppMetadata(
            table, appEntry, path, installedAppNameFromPath(path), fatLabels, registeredSpiffsLabel
        );
        saveIntoNVS();
        launcherRegisterInstalledBackup(path, installedAppNameFromPath(path), oldAppNum, dataPartitions);
    }

    success = true;

DONE:
    resumeSdInstallInput();
    return success;
}

// Reads the .bin layout (app size/offset and the data partitions it carries) without
// touching flash or prompting, so the file browser can size an "Update" before installing.
static bool readSdInstallImage(
    File &file, uint32_t &app_size, uint32_t &app_offset,
    std::vector<LauncherInstallDataPartition> &dataPartitions
) {
    uint8_t partitionEntry[LAUNCHER_PARTITION_ENTRY_SIZE];
    if (!file || file.isDirectory() || file.size() < sizeof(esp_image_header_t)) return false;
    partitionEntry[0] = 0;
    if (file.size() >= 0x8010 && (!file.seek(0x8000) || file.read(partitionEntry, 16) != 16)) return false;

    if (partitionEntry[0] != 0xAA || partitionEntry[1] != 0x50 || partitionEntry[2] != 0x01) {
        app_size = effectiveSdAppSize(file, 0, file.size());
        return true;
    }
    {
        for (int i = 0; i < LAUNCHER_PARTITION_TABLE_SIZE; i += LAUNCHER_PARTITION_ENTRY_SIZE) {
            if (!file.seek(0x8000 + i)) return false;
            if (file.read(partitionEntry, LAUNCHER_PARTITION_ENTRY_SIZE) != LAUNCHER_PARTITION_ENTRY_SIZE)
                return false;
            if (partitionEntry[0] == 0xEB && partitionEntry[1] == 0xEB) break;
            if (partitionEntry[0] == 0xFF && partitionEntry[1] == 0xFF) break;

            if (partitionEntry[0] != 0xAA || partitionEntry[1] != 0x50) return false;
            if (partitionEntry[0x02] == 0x00 &&
                (partitionEntry[0x03] == 0x00 || partitionEntry[0x03] == 0x10 ||
                 partitionEntry[0x03] == 0x20) &&
                app_size == 0) {
                uint32_t declared_app_size = readLe32(partitionEntry + 0x08);
                app_offset = readLe32(partitionEntry + 0x04);
                if (!declared_app_size || app_offset >= file.size()) return false;
                if (declared_app_size > file.size() - app_offset) {
                    app_size = file.size() - app_offset;
                    ML_TRACE(
                        "Using SD app tail size at 0x%06X: 0x%06X (%u bytes), declared partition was "
                        "0x%06X\n",
                        app_offset,
                        app_size,
                        app_size,
                        declared_app_size
                    );
                } else {
                    app_size = declared_app_size;
                }
                app_size = effectiveSdAppSize(file, app_offset, app_size);
                if (!app_size) return false;
            }

            if (partitionEntry[0x02] == 0x01 && (partitionEntry[3] == 0x82 || partitionEntry[3] == 0x83)) {
                LauncherInstallDataPartition dp;
                dp.subtype = partitionEntry[3];
                dp.sourceOffset = readLe32(partitionEntry + 0x04);
                const uint32_t declaredSize = readLe32(partitionEntry + 0x08);
                String declaredLabel = readPartitionLabel(partitionEntry);
                dp.label = declaredLabel.isEmpty() ? "spiffs" : declaredLabel;
                const bool partitionEmpty = sdPartitionIsEmpty(file, dp.sourceOffset);
                // accept data partitions as they are if not "spiffs", unless there's no actual
                // payload to justify the declared size
                if (partitionEmpty && declaredSize <= LAUNCHER_DEFAULT_SPIFFS_THRESHOLD) {
                    dp.partitionSize = LAUNCHER_DEFAULT_SPIFFS_SIZE;
                } else if (dp.label != "spiffs" && declaredSize > LAUNCHER_DEFAULT_SPIFFS_SIZE) {
                    dp.partitionSize = declaredSize;
                } else if (declaredSize > LAUNCHER_DEFAULT_SPIFFS_THRESHOLD) {
                    dp.partitionSize = LAUNCHER_INSTALL_USE_REMAINING_SPIFFS_SIZE;
                } else {
                    dp.partitionSize = LAUNCHER_DEFAULT_SPIFFS_SIZE;
                }
                dp.copySize = partitionEmpty
                                  ? 0
                                  : boundedSdPartitionPayload(
                                        file,
                                        dp.sourceOffset,
                                        declaredSize,
                                        dp.partitionSize == LAUNCHER_INSTALL_USE_REMAINING_SPIFFS_SIZE
                                            ? declaredSize
                                            : dp.partitionSize
                                    );
                if (file.size() < dp.sourceOffset) {
                    dp.copySize = 0;
                    ML_TRACE(
                        "Found SPIFFS table entry without payload: create 0x%06X, copy 0\n", dp.partitionSize
                    );
                } else if (partitionEmpty) {
                    ML_TRACE(
                        "Found empty %s partition at 0x%06X: create 0x%06X, copy 0\n",
                        dp.label.c_str(),
                        dp.sourceOffset,
                        dp.partitionSize
                    );
                }
                dataPartitions.push_back(dp);
            }

            if (partitionEntry[0x02] == 0x01 && partitionEntry[3] == 0x81) {
                LauncherInstallDataPartition dp;
                dp.subtype = 0x81;
                dp.label = readPartitionLabel(partitionEntry);
                uint32_t declaredSize = readLe32(partitionEntry + 0x08);
                dp.sourceOffset = readLe32(partitionEntry + 0x04);
                uint32_t availableSize =
                    dp.sourceOffset != 0 && file.size() > dp.sourceOffset ? file.size() - dp.sourceOffset : 0;
                LauncherPartitionPayloadPlan payload =
                    launcherPartitionFatPayloadPlan(dp.label.c_str(), declaredSize, 0, availableSize);
                dp.partitionSize = payload.partitionSize;
                dp.copySize = payload.copySize;
                dataPartitions.push_back(dp);
                ML_TRACE(
                    "Found FAT %s at 0x%06X: create 0x%06X, copy 0x%06X of declared 0x%06X\n",
                    dp.label.c_str(),
                    dp.sourceOffset,
                    payload.partitionSize,
                    payload.copySize,
                    declaredSize
                );
            }
        }
    }
    return true;
}

String sdFirmwareUpdateTarget(const String &path) {
    String lowerPath = path;
    lowerPath.toLowerCase();
    if (!lowerPath.endsWith(".bin")) return "";
    // Cheap registry check first, so most files never get their image parsed.
    String label = launcherFindAppLabelForSource(path);
    if (label.isEmpty()) return "";
    uint32_t app_size = 0;
    uint32_t app_offset = 0;
    std::vector<LauncherInstallDataPartition> dataPartitions;
    File file = SDM.open(path);
    bool parsed = file && readSdInstallImage(file, app_size, app_offset, dataPartitions) && app_size > 0;
    if (file) file.close();
    return parsed ? launcherInstallUpdateTarget(label, app_size, dataPartitions) : "";
}

/***************************************************************************************
** Function name: updateFromSD
** Description:   this function analyse the .bin and calls installFromSdDynamic
***************************************************************************************/
void updateFromSD(const String &path, const String &updateLabel) {
    uint32_t app_size = 0;
    uint32_t app_offset = 0;
    std::vector<LauncherInstallDataPartition> dataPartitions;

    File file = SDM.open(path);

    if (!file) goto Exit;
    if (!readSdInstallImage(file, app_size, app_offset, dataPartitions)) goto Exit;
    {
        prog_handler = 0; // Install flash update
        {
            auto spiffsIt = std::find_if(
                dataPartitions.begin(), dataPartitions.end(), [](const LauncherInstallDataPartition &d) {
                    return d.subtype != 0x81 && d.label == "spiffs";
                }
            );
            if (spiffsIt != dataPartitions.end()) {
                if (!askSpiffs) {
                    spiffsIt->copySize = 0;
                } else if (spiffsIt->copySize > 0) {
                    bool copySpiffs = true;
                    options = {
                        {ML_TEXT("SPIFFS No",  "Без SPIFFS"), [&]() { copySpiffs = false; } },
                        {ML_TEXT("SPIFFS Yes", "С SPIFFS"),   [&]() { copySpiffs = true; }  },
                        {ML_TEXT("Cancel",     "Отмена"),     [&]() { returnToMenu = true; }}
                    };
                    if (loopOptions(options) < 0 || returnToMenu) {
                        file.close();
                        tft->fillScreen(BGCOLOR);
                        return;
                    }
                    if (!copySpiffs) spiffsIt->copySize = 0;
                    tft->fillRoundRect(6, 6, tftWidth - 12, tftHeight - 12, 5, BGCOLOR);
                }
            }
        }

        log_i("Appsize: %d", app_size);
        log_i("Data partitions: %d", dataPartitions.size());

        if (!installFromSdDynamic(file, path, app_size, app_offset, dataPartitions, updateLabel)) {
            goto Exit;
        }
        file.close();
        displayMsg(ML_TEXT("Complete", "Готово"));

        return (void)releaseHeapObjectsAndReboot();
    }
Exit:
    displayError(ML_TEXT("Update Error.", "Ошибка прошивки"));
}

/***************************************************************************************
** Function name: performDATAUpdate
** Description:   this function performs the update of any data partition by label
***************************************************************************************/
bool performDATAUpdate(Stream &updateSource, size_t updateSize, const char *label) {
    prog_handler = 1;
    progressHandler(0, 500);
    displayRedStripe(ML_TEXT("Updating partition", "Запись раздела"));
    log_i("Updating DATA partition: %s", label);

    const esp_partition_t *partition =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label);
    if (!partition) {
        log_i("FAIL: partition not found: %s", label);
        return false;
    }

    if (!launcherRawUpdateStream(
            updateSource, partition->address, partition->size, updateSize, false, progressHandler
        )) {
        log_i("FAIL updating %s", label);
        return false;
    }

    String patchError;
    if (!launcherPatchReducedLittlefsSuperblocks(partition->address, partition->size, &patchError)) {
        ML_TRACE(
            "LittleFS patch failed after DATA restore label=%s offset=0x%08X size=0x%08X: %s\n",
            label,
            partition->address,
            partition->size,
            patchError.c_str()
        );
        return false;
    }

    log_i("Success updating %s", label);
    return true;
}
