#include "py_runner.h"
#include "app_registry.h"
#include "display.h"
#include "onlineLauncher.h"
#include "sd_functions.h"
#include "utils.h"
#include <FS.h>
#include <SD.h>
#if !defined(SDM_SD)
#include <SD_MMC.h>
#endif
#include <globals.h>

namespace {

String findInstalledMpyLabel() {
    auto apps = launcherListInstalledApps();
    for (const auto &app : apps) {
        String lowerName = app.name;
        lowerName.toLowerCase();
        String lowerLabel = app.label;
        lowerLabel.toLowerCase();
        if (lowerName.indexOf("micropython") >= 0 || lowerName.indexOf("mpy") >= 0 ||
            lowerName.indexOf("python") >= 0 || lowerLabel.indexOf("mpy") >= 0) {
            return app.label;
        }
    }
    return "";
}

String findMpyOnSd() {
    if (!sdcardMounted) return "";
    const char *candidates[] = {
        "/apps/micropython.bin",
        "/micropython.bin",
        "/favs/micropython.bin",
        "/apps/mpy.bin",
        "/mpy.bin",
        "/micropython_cyd_files/micropython.bin",
    };
    for (const char *path : candidates) {
        if (SDM.exists(path)) return String(path);
    }
    return "";
}

void bootMpy() {
    String label = findInstalledMpyLabel();
    if (label.isEmpty()) {
        displayError("MicroPython not in flash! Flash from SD card first.", true);
        return;
    }
    displayMsg("Booting MicroPython...", true);
    launcherBootAppByLabel(label.c_str());
}

void installMpyFromSd() {
    if (!sdcardMounted) {
        displayError("SD card not mounted", true);
        return;
    }
    String mpyPath = findMpyOnSd();
    if (mpyPath.isEmpty()) {
        displayError("micropython.bin not found on SD (put in /apps/)", true);
        return;
    }
    displayMsg("Installing " + mpyPath, true);
    updateFromSD(mpyPath);
}

void downloadMpyToSd() {
    if (!sdcardMounted) {
        displayError("Insert SD Card", true);
        return;
    }
    if (!SDM.exists("/apps")) SDM.mkdir("/apps");
    downloadFileFromUrlPrompt("/apps");
}

} // namespace

bool runPythonFile(const String &path) {
    String mpyLabel = findInstalledMpyLabel();
    if (!mpyLabel.isEmpty()) {
        displayMsg("Booting MicroPython to run scripts...", true);
        launcherBootAppByLabel(mpyLabel.c_str());
        return true;
    }
    displayMsg("Install MicroPython from SD to execute Python scripts", true);
    return false;
}

void pythonConsole() { bootMpy(); }

void pythonMenu() {
    String mpyLabel = findInstalledMpyLabel();
    bool isInstalled = !mpyLabel.isEmpty();
    String mpySd = findMpyOnSd();
    bool hasSdBin = !mpySd.isEmpty();

    std::vector<Option> opts;
    if (isInstalled) {
        opts.push_back({"Boot MicroPython", [=]() { bootMpy(); }});
    }
    if (hasSdBin) {
        opts.push_back({"Install MPY from SD", [=]() { installMpyFromSd(); }});
    } else {
        opts.push_back({"Install MPY from SD", [=]() {
                            displayError("Put micropython.bin into /apps/ on SD card", true);
                        }});
    }
    opts.push_back({"Download MPY URL to SD", [=]() { downloadMpyToSd(); }});
    opts.push_back(
        {"MPY Info", [=]() {
             displayMsg("Full MicroPython runs in 2.4MB OTA slot. Flash micropython.bin via SD!", true);
         }}
    );
    opts.push_back({"Back", [=]() {}});
    loopOptions(opts, false);
}
