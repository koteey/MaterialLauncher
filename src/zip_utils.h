#ifndef __ZIP_UTILS_H
#define __ZIP_UTILS_H

#include <Arduino.h>

__attribute__((noinline)) bool extractZipToFolder(const String &zipPath, const String &destFolder);
__attribute__((noinline)) bool compressPathToZip(const String &srcPath, const String &zipPath);

#endif // __ZIP_UTILS_H
