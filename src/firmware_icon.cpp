#include "firmware_icon.h"
#include "svg_icon_raster.h"
#include "firmware_icon_cache.h"
#include <atomic>
#include "display.h"
#include "sd_functions.h"
#include "ui_text.h"
#include <stdlib.h>
extern String fileToUse;

namespace {
constexpr char Dir[] = "/.material-icons";
constexpr uint32_t Magic = 0x3149434d; // MCI1 — raster + original SVG
FirmwareIconCache cache;
std::atomic<bool> cacheDirty{true};

bool validKey(const String &key) {
    if (key.length() != 18 || !key.startsWith("m_")) return false;
    for (unsigned i=2;i<key.length();++i) {
        char c=key[i];
        if (!((c>='0'&&c<='9')||(c>='a'&&c<='f'))) return false;
    }
    return true;
}
String iconPath(const String &key) {
    return validKey(key)?String(Dir)+"/"+key+".icon":String("");
}
bool readIcon(const String &path, FirmwareSvg::Bitmap &b) {
    File f=SDM.open(path.c_str(),FILE_READ);
    if (!f || f.isDirectory() || f.size()<sizeof(Magic)+sizeof(b)) return false;
    uint32_t magic;
    if(f.read((uint8_t*)&magic,sizeof(magic))!=sizeof(magic)||magic!=Magic) return false;
    if(f.read((uint8_t*)&b,sizeof(b))!=sizeof(b)) return false;
    bool visible=false;
    for(uint8_t kind:b.kind){if(kind>2)return false;if(kind)visible=true;}
    return visible;
}
bool directoryExists(){return SDM.exists(Dir);}
bool loadBitmap(const char *key,FirmwareSvg::Bitmap &b){
    String path=String(Dir)+"/"+key+".icon";
    return readIcon(path,b)||readIcon(path+".bak",b);
}
bool readCached(const String &key,FirmwareSvg::Bitmap &b){
    if(cacheDirty.exchange(false))cache.clear();
    if(!sdcardMounted){cache.clear();return false;}
    if(!validKey(key))return false;
    return cache.get(key.c_str(),b,directoryExists,loadBitmap);
}
bool mountedPath(const String &key,String &path) {
    if(!sdcardMounted)return false;
    path=iconPath(key);
    return !path.isEmpty();
}
bool replaceIcon(const String &dest,const FirmwareSvg::Bitmap &b,const char *svg,size_t n) {
    String tmp=dest+".new",bak=dest+".bak";
    if(!SDM.exists(Dir)&&!SDM.mkdir(Dir))return false;
    if(SDM.exists(tmp)&&!SDM.remove(tmp.c_str()))return false;
    File f=SDM.open(tmp.c_str(),FILE_WRITE);
    if(!f)return false;
    bool written=f.write((const uint8_t*)&Magic,sizeof(Magic))==sizeof(Magic)&&
                 f.write((const uint8_t*)&b,sizeof(b))==sizeof(b)&&
                 f.write((const uint8_t*)svg,n)==n;
    f.flush();f.close();
    if(!written){SDM.remove(tmp.c_str());return false;}
    if(SDM.exists(dest)){
        if(SDM.exists(bak)&&!SDM.remove(bak.c_str())){SDM.remove(tmp.c_str());return false;}
        if(!SDM.rename(dest.c_str(),bak.c_str())){SDM.remove(tmp.c_str());return false;}
    }
    if(!SDM.rename(tmp.c_str(),dest.c_str())){
        if(!SDM.exists(dest)&&SDM.exists(bak))SDM.rename(bak.c_str(),dest.c_str());
        SDM.remove(tmp.c_str());return false;
    }
    // A previous file stays recoverable until the new one has been written and installed.
    SDM.remove(bak.c_str());
    return true;
}
}

// May be called from an SD mount handler; cache memory is only released by UI reads.
void firmwareInvalidateIconCache(){cacheDirty.store(true);}
bool firmwareHasIcon(const String &key){
    FirmwareSvg::Bitmap b;
    return readCached(key,b);
}

bool firmwareChooseIcon(const String &key){
    const String dest=iconPath(key);
    if(dest.isEmpty()||!setupSdCard()){
        displayError(ML_TEXT("SD unavailable","SD недоступна"));return false;
    }
    // Reuse the SD picker; its normal BIN-only filter must not hide .svg files.
    const bool oldBins=onlyBins,oldReturn=returnToMenu;
    const String oldFileToUse=fileToUse;
    std::vector<Option> oldOptions;
    oldOptions.swap(options);
    onlyBins=false;
    String source=loopSD(true);
    bool cancelled=returnToMenu;
    options.clear();oldOptions.swap(options);
    onlyBins=oldBins;returnToMenu=oldReturn;
    fileToUse=oldFileToUse;
    if(cancelled||source.isEmpty())return false;
    String ext=source;ext.toLowerCase();
    if(!ext.endsWith(".svg")){
        displayError(ML_TEXT("Select an SVG file","Выберите файл SVG"));return false;
    }
    File f=SDM.open(source.c_str(),FILE_READ);
    size_t n=f?f.size():0;
    if(!f||f.isDirectory()||!n||n>FirmwareSvg::MaxInput){
        displayError(ML_TEXT("SVG: max 8 KiB","SVG: максимум 8 КиБ"));return false;
    }
    char *svg=(char*)malloc(n+1);
    FirmwareSvg::Bitmap *b=(FirmwareSvg::Bitmap*)malloc(sizeof(FirmwareSvg::Bitmap));
    if(!svg||!b){free(svg);free(b);return false;}
    bool ok=f.read((uint8_t*)svg,n)==n;
    f.close();svg[n]=0;
    ok=ok&&FirmwareSvg::rasterize(svg,n,*b);
    if(!ok){
        free(svg);free(b);displayError(ML_TEXT("Invalid or unsupported SVG","SVG не поддерживается"));return false;
    }
    ok=replaceIcon(dest,*b,svg,n);
    firmwareInvalidateIconCache();
    free(svg);free(b);
    if(ok)displayMsg(ML_TEXT("Icon saved","Иконка сохранена"));
    else displayError(ML_TEXT("Could not save icon","Не удалось сохранить иконку"));
    return ok;
}

bool firmwareRemoveIcon(const String &key){
    String path;
    if(!mountedPath(key,path))return false;
    bool ok=true;
    String tmp=path+".new",bak=path+".bak";
    if(SDM.exists(tmp.c_str()))ok=SDM.remove(tmp.c_str());
    if(ok&&SDM.exists(bak.c_str()))ok=SDM.remove(bak.c_str());
    if(ok&&SDM.exists(path.c_str()))ok=SDM.remove(path.c_str());
    firmwareInvalidateIconCache();
    if(ok)displayMsg(ML_TEXT("Icon reset","Иконка сброшена"));
    else displayError(ML_TEXT("Could not reset icon","Не удалось сбросить иконку"));
    return ok;
}

bool firmwareDrawIcon(const String &key,int cx,int cy,int side,uint16_t fg,uint16_t bg) {
    if(side<6||key.isEmpty())return false;
    FirmwareSvg::Bitmap b;
    if(!readCached(key,b))return false;
    if(side>FirmwareSvg::Side)side=FirmwareSvg::Side;
    uint16_t pixels[FirmwareSvg::Side*FirmwareSvg::Side];
    for(int y=0;y<side;++y)for(int x=0;x<side;++x) {
        int i=(y*FirmwareSvg::Side/side)*FirmwareSvg::Side+x*FirmwareSvg::Side/side;
        pixels[y*side+x]=b.kind[i]==2?fg:b.kind[i]==1?b.color[i]:bg;
    }
    bool swap=tft->getSwapBytes();
    tft->setSwapBytes(false);
    tft->pushImage(cx-side/2,cy-side/2,side,side,pixels);
    tft->setSwapBytes(swap);
    return true;
}
