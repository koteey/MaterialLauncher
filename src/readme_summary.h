#pragma once
#include <Arduino.h>

// CYD-Firmware-Collection uses Russian headings. Some READMEs have
// just a lead paragraph under the title. Stop before tables/instructions.
inline String readmeSummary(String &md) {
    md.replace("\r", "");
    int start = md.indexOf("## Описание");
    if (start < 0) start = md.indexOf("## Назначение");
    if (start < 0) start = md.indexOf("## Description");
    if (start < 0 && md.startsWith("# ")) start = 0;
    if (start >= 0) {
        start = md.indexOf('\n', start);
        if (start < 0) return "";
        md.remove(0, start + 1);
    }
    md.trim();
    if (md.startsWith("#") || md.startsWith("|")) return "";
    md.replace("\n## Назначение\n", "\n");
    int end = md.indexOf("\n#");
    if (end >= 0) md.remove(end);
    md.replace("«", "\"");
    md.replace("»", "\"");
    md.replace("—", "-");
    md.replace("×", "x");
    md.replace("**", "");
    md.replace("\n\n", "\n"); md.replace("\n", " ");
    md.trim();
    return md;
}
