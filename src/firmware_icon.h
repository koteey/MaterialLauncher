#pragma once
#include <Arduino.h>

// key = firmwareMetadataKey(source) shared by installed and favorite cards.
void firmwareInvalidateIconCache();
bool firmwareHasIcon(const String &key);
bool firmwareChooseIcon(const String &key);
bool firmwareRemoveIcon(const String &key);
bool firmwareDrawIcon(const String &key, int cx, int cy, int side, uint16_t fg, uint16_t bg);
