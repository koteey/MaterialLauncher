#pragma once
#include <Arduino.h>

// Firmware identity follows its source filename (including version), not its
// installed display name. Already-normalized m_<16 hex> keys are accepted.
String firmwareMetadataKey(const String &sourcePath);
String firmwareCategoryFor(const String &sourcePath);
String firmwareCategoryName(const String &id);
bool firmwareCategoryMatches(const String &sourcePath, const String &filter);
// Filter: "" = all, "0" = uncategorized, otherwise persistent category ID.
bool firmwareChooseCategoryFilter(String &filter);
bool firmwareNormalizeCategoryFilter(String &filter);
bool firmwareSetCategory(const String &path, const String &id);
void firmwareAssignCategoryMenu(const String &sourcePath);
