"""Exercise production favorites storage/page functions with a fake SD/NVS."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
src = (ROOT / "src/settings.cpp").read_text(encoding="utf-8")
def section(a, b):
    return src[src.index(a):src.index(b, src.index(a))]

production = (
    section("constexpr const char *kFavoriteBinaryPathsKey", "uint32_t crc32(")
    + section("static std::vector<String> legacyFavoritePaths()", "bool getKeyBinding(")
)
harness = r'''
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <vector>
class String {
    std::string s;
public:
    String()=default;
    String(const char* x):s(x?x:""){}
    String(std::string x):s(std::move(x)){}
    String(int x):s(std::to_string(x)){}
    const char* c_str() const { return s.c_str(); }
    size_t length() const { return s.size(); }
    bool isEmpty() const { return s.empty(); }
    void trim(){ auto a=s.find_first_not_of(" \t\r\n"); if(a==std::string::npos){s.clear();return;} s=s.substr(a,s.find_last_not_of(" \t\r\n")-a+1); }
    int indexOf(char c,int start=0) const { auto p=s.find(c,start);return p==std::string::npos?-1:int(p); }
    int lastIndexOf(char c) const { auto p=s.rfind(c);return p==std::string::npos?-1:int(p); }
    String substring(size_t a) const { return a>s.size()?String():String(s.substr(a)); }
    String substring(size_t a,size_t b) const { return a>s.size()?String():String(s.substr(a,b-a)); }
    bool startsWith(const char* x) const { return s.rfind(x,0)==0; }
    bool endsWith(const char* x) const { size_t n=strlen(x); return s.size()>=n&&s.compare(s.size()-n,n,x)==0; }
    void toUpperCase(){ for(char &c:s)c=std::toupper((unsigned char)c); }
    bool equalsIgnoreCase(const String &x) const { String a=*this,b=x;a.toUpperCase();b.toUpperCase();return a.s==b.s; }
    String& operator+=(char c){s+=c;return *this;}
    String& operator+=(const String& x){s+=x.s;return *this;}
    friend String operator+(const String&a,const String& b){return String(a.s+b.s);}
};
#define FILE_READ "r"
#define FILE_WRITE "w"
#define ML_TEXT(en,ru) en
static bool mounted=true, failWrite=false, failNvs=false;
static int fsWrites=0, nvsWrites=0, errors=0;
struct Node { bool dir; std::string data; };
static std::map<std::string,Node> nodes;
class File {
    std::string path; bool valid=false; size_t pos=0, iter=0;
public:
    File()=default;
    File(const std::string&p):path(p),valid(true){}
    operator bool() const {return valid;}
    bool isDirectory() const{return valid&&nodes.at(path).dir;}
    size_t size() const{return valid?nodes.at(path).data.size():0;}
    void close(){valid=false;}
    void flush(){}
    size_t read(uint8_t*b,size_t n){if(!valid)return 0;auto &d=nodes.at(path).data;n=std::min(n,d.size()-pos);memcpy(b,d.data()+pos,n);pos+=n;return n;}
    size_t write(const uint8_t*b,size_t n){if(!valid||failWrite)return 0;nodes[path].data.append((const char*)b,n);++fsWrites;return n;}
    String getNextFileName(bool *dir){if(!isDirectory())return "";size_t i=0;std::string prefix=path+"/";for(auto &kv:nodes){if(kv.first.rfind(prefix,0)!=0||kv.first.find('/',prefix.size())!=std::string::npos)continue;if(i++<iter)continue;++iter;*dir=kv.second.dir;return kv.first;}return "";}
};
struct FakeSD {
    bool exists(const String&p){return nodes.count(p.c_str());}
    bool mkdir(const String&p){++fsWrites;return nodes.emplace(p.c_str(),Node{true,{}}).second;}
    File open(const String&p,const char* mode){if(!mounted)return File();if(*mode=='w'){++fsWrites;nodes[p.c_str()]={false,{}};}return exists(p)?File(p.c_str()):File();}
    bool remove(const String&p){++fsWrites;return nodes.erase(p.c_str());}
    bool rename(const String&a,const String&b){if(!exists(a)||exists(b))return false;++fsWrites;auto v=nodes.at(a.c_str());nodes.erase(a.c_str());nodes[b.c_str()]=v;return true;}
} SDM;
bool &sdcardMounted = mounted;
bool setupSdCard(){return mounted;}
void yield(){}
uint32_t launcherMillis(){static uint32_t t=0;return t+=81;}
void displayError(const char*){++errors;}
void displayMsg(const char*){}
int BGCOLOR=0,FGCOLOR=1,ALCOLOR=2,tftWidth=320,tftHeight=240,_fm=1,LH=8;
struct Screen {template<class...A>void fillScreen(A...){}template<class...A>void setTextColor(A...){}template<class...A>void setTextSize(A...){}template<class...A>void drawCentreString(A...){}template<class...A>void drawRect(A...){}template<class...A>void fillRect(A...){}void display(){}} screen,*tft=&screen;
namespace lnvs {
std::string stored;
struct Handle{Handle(const char*,bool){}operator bool(){return true;}int raw(){return 0;}bool commit(){return !failNvs;}};
String getString(const char*,const char*,size_t max){return stored.size()>max?String():String(stored);}
bool eraseKey(int,const char*){if(failNvs)return false;++nvsWrites;stored.clear();return true;}
bool setString(int,const char*,const char* value){if(failNvs)return false;++nvsWrites;stored=value;return true;}
}
'''
tests = r'''
int main(){
    nodes["/favs"]={true,{}};
    for(int i=0;i<1000;++i){char p[64];snprintf(p,sizeof(p),"/favs/app%04d.BiN",i);nodes[p]={false,"data"};}
    nodes["/favs/not.bin"]={true,{}};
    nodes["/favs/.ml-copy-0.part"]={false,"incomplete"};
    nodes["/favs/info.txt"]={false,"readme"};
    nodes["/origin"]={true,{}};
    for(int i=0;i<40;++i){char p[128];snprintf(p,sizeof(p),"/origin/legacy-very-long-name-%03d.bin",i);nodes[p]={false,"old"};if(!lnvs::stored.empty())lnvs::stored+='\n';lnvs::stored+=p;}
    lnvs::stored+="\n/favs/app0000.BiN\n/origin/missing.bin\n/origin/legacy-very-long-name-003.bin";
    assert(lnvs::stored.size()>511 && lnvs::stored.size()<4095);
    std::vector<String> entries;size_t total=0;std::vector<std::string> seen;
    const auto all=std::function<bool(const String&)>{};
    for(size_t offset=0;offset<1040;offset+=5){assert(getFavoriteBinaryPage(offset,5,all,entries,total));assert(total==1040);assert(entries.size()==5);for(auto&e:entries)seen.emplace_back(e.c_str());}
    File cursor;
    assert(getFavoriteBinaryPage(0,96,all,entries,total,&cursor));
    assert(cursor && total==8 && entries.size()==8);
    while(cursor)assert(getFavoriteBinaryPage(0,96,all,entries,total,&cursor));
    assert(total==1040 && entries.size()>5);
    std::cout<<"initial read: 8/1040, idle count PASS"<<std::endl;
    size_t scans=0,base=0;
    entries.clear();
    for(size_t start=0;start<1040;start+=5){
        if(start+5>base+entries.size()){
            base=start;++scans;
            assert(getFavoriteBinaryPage(base,96,all,entries,total));
        }
        for(int i=0;i<5;i++)assert(seen[start+i]==entries[start+i-base].c_str());
    }
    assert(scans<20);
    std::cout<<"cached scans on 208 pages: "<<scans<<std::endl;
    std::sort(seen.begin(),seen.end());assert(std::unique(seen.begin(),seen.end())==seen.end());
    assert(getFavoriteBinaryPage(1040,5,all,entries,total)&&entries.empty()&&total==1040);
    assert(fsWrites==0&&nvsWrites==0);
    assert(getFavoriteBinaryPage(0,5,[](const String&p){return p.startsWith("/origin/");},entries,total)&&total==40&&entries.size()==5);
    assert(getFavoriteBinaryPage(35,5,[](const String&p){return p.startsWith("/origin/");},entries,total)&&total==40&&entries.size()==5);
    assert(isFavoriteBinaryPath("/favs/app0999.BiN"));
    assert(removeFavoriteBinaryPath("/origin/legacy-very-long-name-039.bin"));
    assert(nodes.count("/origin/legacy-very-long-name-039.bin")==1);
    assert(removeFavoriteBinaryPath("/favs/app0999.BiN")&&nodes.count("/favs/app0999.BiN")==0);
    assert(getFavoriteBinaryPage(1035,5,all,entries,total)&&total==1038&&entries.size()==3);
    assert(getFavoriteBinaryPage(1040,5,all,entries,total)&&entries.empty());
    // New favorites don't write the length-limited NVS list.
    nodes["/origin/new.bin"]={false,"hello"};
    const int oldNvs=nvsWrites;
    assert(addFavoriteBinaryPath("/origin/new.bin")&&nodes.at("/favs/new.bin").data=="hello");
    assert(nvsWrites==oldNvs&&nodes.count("/favs/.ml-copy-1.part")==0);
    nodes["/origin/new.bin"].data="different";
    assert(!addFavoriteBinaryPath("/origin/new.bin")&&nodes.at("/favs/new.bin").data=="hello");
    nodes["/origin/fail.bin"]={false,"fail"};
    failWrite=true;assert(!addFavoriteBinaryPath("/origin/fail.bin")&&nodes.count("/favs/fail.bin")==0&&nodes.count("/favs/.ml-copy-1.part")==0);
    failWrite=false;
    assert(removeFavoriteBinaryPath("/favs/../origin/new.bin")&&nodes.count("/origin/new.bin")==1);
    mounted=false;assert(!getFavoriteBinaryPage(0,5,all,entries,total));mounted=true;
    std::cout<<"1000 physical + 40 legacy favorites, 208 pages, filter, deletion, staging, collision, write failure, unmounted: PASS\n";
}
'''
with tempfile.TemporaryDirectory(prefix="favorites-test-", dir=Path(__file__).parent) as td:
    path = Path(td)/"test.cpp"
    path.write_text(harness+production.replace("File *cursor\n)", "File *cursor = nullptr\n)")+tests, encoding="utf-8")
    exe = str(Path(td)/"test.exe")
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-O2", str(path), "-o", exe], check=True)
    subprocess.run([exe], check=True)
