#pragma once
#include "svg_icon_raster.h"
#include <stdlib.h>
#include <string.h>

// The cache owns no SD objects, retains only five positive raster copies,
// and remembers negative results without a raster allocation.
// Call clear() when icons are changed or the card/screen changes.
class FirmwareIconCache {
    struct Entry {
        char key[19]{};
        FirmwareSvg::Bitmap *data=nullptr;
    };
    static constexpr unsigned Slots=20, MaxBitmaps=5;
    Entry entries[Slots];
    unsigned next=0, positives=0;
    uint8_t directory=0;  // 0 unknown, 1 absent, 2 exists

    void erase(Entry &e) {
        if(e.data){free(e.data);--positives;}
        e.data=nullptr;e.key[0]=0;
    }
public:
    using Probe=bool(*)();
    using Load=bool(*)(const char *,FirmwareSvg::Bitmap &);
    void clear() {
        for(auto &e:entries)erase(e);
        next=0;directory=0;
    }
    bool get(const char *key,FirmwareSvg::Bitmap &out,Probe probe,Load load) {
        if(!directory)directory=probe()?2:1;
        if(directory==1)return false;
        for(auto &e:entries) {
            if(!strcmp(e.key,key)){
                if(!e.data)return false;
                memcpy(&out,e.data,sizeof(out));
                return true;
            }
        }
        bool found=load(key,out);
        Entry &slot=entries[next];
        next=(next+1)%Slots;
        erase(slot);
        if(found){
            if(positives>=MaxBitmaps){
                // Oldest positive on the ring; invalidate the key, not a negative result.
                for(unsigned i=0;i<Slots;++i) {
                    Entry &e=entries[(next+i)%Slots];
                    if(e.data){erase(e);break;}
                }
            }
            slot.data=(FirmwareSvg::Bitmap*)malloc(sizeof(out));
            if(!slot.data)return true; // render this read even when no cache memory remains
            memcpy(slot.data,&out,sizeof(out));
            ++positives;
        }
        memcpy(slot.key,key,19); // caller guarantees canonical 18-byte key + NUL
        return found;
    }
};
