#include "zip_utils.h"
#include "display.h"
#include "idf/launcher_platform.h"
#include "sd_functions.h"
#include "utils.h"
#include <FS.h>
#include <SD.h>
#if !defined(SDM_SD)
#include <SD_MMC.h>
#endif
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>
#include <globals.h>
#include <miniz.h>

namespace {

uint16_t rd16(const uint8_t *p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}
uint32_t rd32(const uint8_t *p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
void wr16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
void wr32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }

bool ensureParentDirs(const String &filePath) {
    int slash = filePath.indexOf('/', 1);
    while (slash > 0) {
        String dir = filePath.substring(0, slash);
        if (!SDM.exists(dir) && !SDM.mkdir(dir)) return false;
        slash = filePath.indexOf('/', slash + 1);
    }
    return true;
}

String sanitizeZipEntryName(const String &raw) {
    String s = raw;
    s.replace("\\", "/");
    while (s.startsWith("/")) s.remove(0, 1);
    if (s.indexOf("..") >= 0) return "";
    return s;
}

static File *gZipOutFile = nullptr;
static uint32_t gZipOutBytes = 0;

int tdeflFilePut(const void *pBuf, int len, void *pUser) {
    (void)pUser;
    if (!gZipOutFile || len <= 0) return 1;
    size_t w = gZipOutFile->write(static_cast<const uint8_t *>(pBuf), len);
    gZipOutBytes += static_cast<uint32_t>(w);
    return w == static_cast<size_t>(len) ? 1 : 0;
}

bool addFileToZip(
    File &zipFile, File &cdFile, const String &diskPath, const String &relName, tdefl_compressor *comp,
    uint16_t &entryCount
) {
    File in = SDM.open(diskPath, FILE_READ);
    if (!in || in.isDirectory()) {
        if (in) in.close();
        return true;
    }

    uint32_t localOffset = static_cast<uint32_t>(zipFile.position());
    uint32_t uncompSize = static_cast<uint32_t>(in.size());
    uint16_t nameLen = static_cast<uint16_t>(relName.length());

    uint8_t lfh[30] = {0};
    wr32(lfh, 0x04034B50UL);
    wr16(lfh + 4, 20);
    wr16(lfh + 12, 0x5421);
    wr16(lfh + 26, nameLen);
    zipFile.write(lfh, 30);
    zipFile.write(reinterpret_cast<const uint8_t *>(relName.c_str()), nameLen);

    uint8_t ioBuf[1024];
    uint32_t crc = 0;
    uint16_t method = 0;
    uint32_t compSize = 0;
    uint32_t payloadStart = static_cast<uint32_t>(zipFile.position());

    if (comp && uncompSize > 0) {
        method = 8;
        gZipOutFile = &zipFile;
        gZipOutBytes = 0;
        tdefl_init(comp, tdeflFilePut, nullptr, TDEFL_DEFAULT_MAX_PROBES);
        bool defOk = true;
        while (in.available()) {
            size_t r = in.read(ioBuf, sizeof(ioBuf));
            if (r == 0) break;
            crc = esp_rom_crc32_le(crc, ioBuf, r);
            if (tdefl_compress_buffer(comp, ioBuf, r, TDEFL_NO_FLUSH) != TDEFL_STATUS_OKAY) {
                defOk = false;
                break;
            }
        }
        if (defOk && tdefl_compress_buffer(comp, nullptr, 0, TDEFL_FINISH) == TDEFL_STATUS_DONE) {
            compSize = gZipOutBytes;
        } else {
            method = 0;
            in.seek(0);
            zipFile.seek(payloadStart);
            crc = 0;
            compSize = 0;
        }
    }

    if (method == 0) {
        while (in.available()) {
            size_t r = in.read(ioBuf, sizeof(ioBuf));
            if (r == 0) break;
            crc = esp_rom_crc32_le(crc, ioBuf, r);
            zipFile.write(ioBuf, r);
            compSize += static_cast<uint32_t>(r);
        }
    }
    in.close();

    uint32_t endPos = static_cast<uint32_t>(zipFile.position());
    wr16(lfh + 8, method);
    wr32(lfh + 14, crc);
    wr32(lfh + 18, compSize);
    wr32(lfh + 22, uncompSize);
    zipFile.seek(localOffset);
    zipFile.write(lfh, 30);
    zipFile.seek(endPos);

    uint8_t cdh[46] = {0};
    wr32(cdh, 0x02014B50UL);
    wr16(cdh + 4, 20);
    wr16(cdh + 6, 20);
    wr16(cdh + 10, method);
    wr16(cdh + 14, 0x5421);
    wr32(cdh + 16, crc);
    wr32(cdh + 20, compSize);
    wr32(cdh + 24, uncompSize);
    wr16(cdh + 28, nameLen);
    wr32(cdh + 42, localOffset);
    cdFile.write(cdh, 46);
    cdFile.write(reinterpret_cast<const uint8_t *>(relName.c_str()), nameLen);
    ++entryCount;
    return true;
}

void zipWalkAndAdd(
    File &zipFile, File &cdFile, const String &path, const String &prefix, tdefl_compressor *comp,
    uint16_t &entryCount
) {
    File dir = SDM.open(path);
    if (!dir) return;
    if (!dir.isDirectory()) {
        dir.close();
        String base = path.substring(path.lastIndexOf('/') + 1);
        addFileToZip(zipFile, cdFile, path, prefix.isEmpty() ? base : prefix, comp, entryCount);
        return;
    }
    File entry = dir.openNextFile();
    while (entry) {
        String name = entry.name();
        int slash = name.lastIndexOf('/');
        if (slash >= 0) name = name.substring(slash + 1);
        String full = (path == "/" ? "" : path) + "/" + name;
        String rel = prefix.isEmpty() ? name : (prefix + "/" + name);
        bool isDir = entry.isDirectory();
        entry.close();
        if (isDir) zipWalkAndAdd(zipFile, cdFile, full, rel, comp, entryCount);
        else {
            addFileToZip(zipFile, cdFile, full, rel, comp, entryCount);
            progressHandler(entryCount, entryCount + 1);
        }
        entry = dir.openNextFile();
    }
    dir.close();
}

} // namespace

bool extractZipToFolder(const String &zipPath, const String &destFolder) {
    File zf = SDM.open(zipPath, FILE_READ);
    if (!zf) {
        displayError("Cannot open ZIP");
        return false;
    }
    size_t fsize = zf.size();
    if (fsize < 22) {
        zf.close();
        displayError("Invalid ZIP");
        return false;
    }

    size_t searchLen = fsize > 2048 ? 2048 : fsize;
    uint8_t *tail = static_cast<uint8_t *>(malloc(searchLen));
    if (!tail) {
        zf.close();
        displayError("Out of memory");
        return false;
    }
    zf.seek(fsize - searchLen);
    zf.read(tail, searchLen);

    int eocdIdx = -1;
    for (int i = static_cast<int>(searchLen) - 22; i >= 0; --i) {
        if (rd32(tail + i) == 0x06054B50UL) {
            eocdIdx = i;
            break;
        }
    }
    if (eocdIdx < 0) {
        free(tail);
        zf.close();
        displayError("ZIP EOCD not found");
        return false;
    }

    uint16_t entries = rd16(&tail[eocdIdx + 10]);
    uint32_t cdOffset = rd32(&tail[eocdIdx + 16]);
    free(tail);
    zf.seek(cdOffset);

    tinfl_decompressor *decomp = static_cast<tinfl_decompressor *>(malloc(sizeof(tinfl_decompressor)));
    uint8_t *dict = static_cast<uint8_t *>(malloc(TINFL_LZ_DICT_SIZE));
    uint8_t inBuf[1024];
    if (!decomp || !dict) {
        free(decomp);
        free(dict);
        zf.close();
        displayError("Out of memory");
        return false;
    }

    String baseDest = destFolder;
    if (baseDest.endsWith("/") && baseDest.length() > 1) baseDest.remove(baseDest.length() - 1);
    if (baseDest != "/" && !SDM.exists(baseDest)) SDM.mkdir(baseDest);

    bool okAll = true;
    for (uint16_t e = 0; e < entries; ++e) {
        progressHandler(e + 1, entries);
        uint8_t cdh[46];
        if (zf.read(cdh, 46) != 46 || rd32(cdh) != 0x02014B50UL) {
            okAll = false;
            break;
        }
        uint16_t method = rd16(cdh + 10);
        uint32_t expCrc = rd32(cdh + 16);
        uint32_t compSize = rd32(cdh + 20);
        uint16_t nameLen = rd16(cdh + 28);
        uint16_t extraLen = rd16(cdh + 30);
        uint16_t cmtLen = rd16(cdh + 32);
        uint32_t localOff = rd32(cdh + 42);

        char nb[128];
        uint16_t rn = nameLen < 127 ? nameLen : 127;
        size_t got = zf.read(reinterpret_cast<uint8_t *>(nb), rn);
        nb[got] = '\0';
        String name(nb);
        uint32_t nextCdPos = static_cast<uint32_t>(zf.position()) + (nameLen - rn) + extraLen + cmtLen;

        String cleanName = sanitizeZipEntryName(name);
        if (!cleanName.isEmpty()) {
            String outPath = (baseDest == "/" ? "" : baseDest) + "/" + cleanName;
            if (cleanName.endsWith("/")) {
                ensureParentDirs(outPath);
            } else if (ensureParentDirs(outPath)) {
                zf.seek(localOff);
                uint8_t lfh[30];
                if (zf.read(lfh, 30) == 30 && rd32(lfh) == 0x04034B50UL) {
                    zf.seek(localOff + 30 + rd16(lfh + 26) + rd16(lfh + 28));
                    File out = SDM.open(outPath, FILE_WRITE);
                    if (!out) {
                        okAll = false;
                    } else {
                        uint32_t crc = 0;
                        uint32_t rem = compSize;
                        if (method == 0) {
                            while (rem > 0) {
                                size_t chunk = rem > sizeof(inBuf) ? sizeof(inBuf) : rem;
                                size_t r = zf.read(inBuf, chunk);
                                if (r == 0) {
                                    okAll = false;
                                    break;
                                }
                                crc = esp_rom_crc32_le(crc, inBuf, r);
                                out.write(inBuf, r);
                                rem -= static_cast<uint32_t>(r);
                            }
                        } else if (method == 8) {
                            tinfl_init(decomp);
                            size_t inPos = 0, inAvail = 0, dictOfs = 0;
                            for (;;) {
                                if (inPos >= inAvail && rem > 0) {
                                    size_t chunk = rem > sizeof(inBuf) ? sizeof(inBuf) : rem;
                                    inAvail = zf.read(inBuf, chunk);
                                    inPos = 0;
                                    rem -= static_cast<uint32_t>(inAvail);
                                }
                                size_t inBytes = inAvail - inPos;
                                size_t outBytes = TINFL_LZ_DICT_SIZE - dictOfs;
                                uint32_t flags = (rem > 0) ? TINFL_FLAG_HAS_MORE_INPUT : 0;
                                tinfl_status st = tinfl_decompress(
                                    decomp, inBuf + inPos, &inBytes, dict, dict + dictOfs, &outBytes, flags
                                );
                                inPos += inBytes;
                                if (outBytes > 0) {
                                    crc = esp_rom_crc32_le(crc, dict + dictOfs, outBytes);
                                    out.write(dict + dictOfs, outBytes);
                                    dictOfs = (dictOfs + outBytes) & (TINFL_LZ_DICT_SIZE - 1);
                                }
                                if (st == TINFL_STATUS_DONE) break;
                                if (st < 0 || (inBytes == 0 && outBytes == 0 && rem == 0)) {
                                    okAll = false;
                                    break;
                                }
                            }
                        } else {
                            okAll = false;
                        }
                        out.close();
                        if (crc != expCrc) okAll = false;
                    }
                }
            }
        }
        zf.seek(nextCdPos);
    }

    free(decomp);
    free(dict);
    zf.close();
    if (okAll) displayMsg("ZIP extracted", true);
    else displayError("ZIP extract partial/err");
    return okAll;
}

bool compressPathToZip(const String &srcPath, const String &zipPath) {
    tdefl_compressor *comp = nullptr;
    if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) >= sizeof(tdefl_compressor) + 16384) {
        comp = static_cast<tdefl_compressor *>(malloc(sizeof(tdefl_compressor)));
    }

    String cdTmpPath = zipPath + ".cdtmp";
    File zf = SDM.open(zipPath, FILE_WRITE);
    File cf = SDM.open(cdTmpPath, FILE_WRITE);
    if (!zf || !cf) {
        if (zf) zf.close();
        if (cf) cf.close();
        free(comp);
        displayError("Cannot create ZIP");
        return false;
    }

    uint16_t entryCount = 0;
    zipWalkAndAdd(zf, cf, srcPath, "", comp, entryCount);
    cf.close();

    if (entryCount == 0) {
        zf.close();
        SDM.remove(zipPath);
        SDM.remove(cdTmpPath);
        free(comp);
        displayError("Nothing to zip");
        return false;
    }

    uint32_t cdOffset = static_cast<uint32_t>(zf.position());
    File cfRead = SDM.open(cdTmpPath, FILE_READ);
    uint32_t cdSize = 0;
    if (cfRead) {
        uint8_t buf[512];
        while (cfRead.available()) {
            size_t r = cfRead.read(buf, sizeof(buf));
            if (r == 0) break;
            zf.write(buf, r);
            cdSize += static_cast<uint32_t>(r);
        }
        cfRead.close();
    }
    SDM.remove(cdTmpPath);

    uint8_t eocd[22] = {0};
    wr32(eocd, 0x06054B50UL);
    wr16(eocd + 8, entryCount);
    wr16(eocd + 10, entryCount);
    wr32(eocd + 12, cdSize);
    wr32(eocd + 16, cdOffset);
    zf.write(eocd, 22);
    zf.close();
    free(comp);

    displayMsg(comp ? "ZIP compressed" : "ZIP stored (fast)", true);
    return true;
}
