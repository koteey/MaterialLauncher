#include "svg_icon_raster.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <new>
#include <string.h>

namespace FirmwareSvg {
namespace {
struct Value { const char *p; size_t n; };
bool eq(Value a, const char *b) { return a.p && a.n == strlen(b) && !memcmp(a.p,b,a.n); }
bool isName(char c) { return isalnum((unsigned char)c) || c=='_' || c=='-' || c==':'; }
Value attr(char *tag, const char *name) {
    char *p=tag;
    while (*p && !isspace((unsigned char)*p)) ++p;
    while (*p) {
        while (*p && (isspace((unsigned char)*p)||*p=='/')) ++p;
        char *a=p;
        while (isName(*p)) ++p;
        if (a==p) break;
        size_t n=p-a;
        while (isspace((unsigned char)*p)) ++p;
        if (*p++!='=') break;
        while (isspace((unsigned char)*p)) ++p;
        char q=*p++;
        if(q!='\''&&q!='"') break;
        char *v=p;
        while(*p && *p!=q) ++p;
        if(!*p) break;
        if(n==strlen(name)&&!memcmp(a,name,n)) return {v,(size_t)(p-v)};
        ++p;
    }
    return {nullptr,0};
}
Value style(char *tag,const char *name) {
    Value direct=attr(tag,name), v=attr(tag,"style");
    const char *p=v.p,*end=p?v.p+v.n:nullptr;
    while(p && p<end) {
        while(p<end&&(isspace((unsigned char)*p)||*p==';')) ++p;
        const char *a=p;
        while(p<end&&*p!=':'&&*p!=';') ++p;
        if(p==end) break;
        if(*p!=':') { ++p; continue; }
        const char *b=p++;
        while(b>a&&isspace((unsigned char)b[-1])) --b;
        while(p<end&&isspace((unsigned char)*p)) ++p;
        const char *s=p;
        while(p<end&&*p!=';') ++p;
        const char *e=p;
        while(e>s&&isspace((unsigned char)e[-1])) --e;
        if((size_t)(b-a)==strlen(name)&&!memcmp(a,name,b-a)) return {s,(size_t)(e-s)};
    }
    return direct;
}
struct Numbers {
    const char *p,*end;
    void skip() { while(p && p<end && (isspace((unsigned char)*p)||*p==',')) ++p; }
    bool more() { skip(); return p&&p<end; }
    bool num(float &v) {
        if(!more()) return false;
        char *e=nullptr; v=strtof(p,&e);
        if(e==p||e>end||!isfinite(v)||fabsf(v)>1000000) return false;
        p=e; return true;
    }
};
bool scalar(Value v,float &out) {
    if(!v.p) return false;
    Numbers p{v.p,v.p+v.n};
    if(!p.num(out)) return false;
    if(!p.more()) return true;
    return p.end-p.p==2 && !memcmp(p.p,"px",2);
}
float number(char *tag,const char *name,float def=0) {
    float x; return scalar(attr(tag,name),x)?x:def;
}
struct Color { uint16_t rgb; uint8_t kind; };
uint16_t rgb565(unsigned r,unsigned g,unsigned b) { return ((r&248)<<8)|((g&252)<<3)|(b>>3); }
int hex(char c) {
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    if(c>='A'&&c<='F')return c-'A'+10;
    return -1;
}
bool paint(Value v, Color &c) {
    if(!v.p || eq(v,"inherit"))return true;
    if(eq(v,"none")||eq(v,"transparent")){c={0,0};return true;}
    if(eq(v,"currentColor")){c={0,2};return true;}
    if(v.p[0]=='#' && (v.n==4||v.n==7)) {
        unsigned n=0;
        for(size_t i=1;i<v.n;++i){int k=hex(v.p[i]);if(k<0)return false; n=(n<<4)|k;}
        c={v.n==4?rgb565(((n>>8)&15)*17,((n>>4)&15)*17,(n&15)*17):
                     rgb565(n>>16,(n>>8)&255,n&255),1}; return true;
    }
    static const char *names[]={"black","white","red","green","blue","yellow","gray","grey","orange","purple"};
    static const uint16_t colors[]={0,65535,0xf800,0x0400,0x001f,0xffe0,0x8410,0x8410,0xfd20,0x8010};
    for(size_t i=0;i<sizeof(colors)/sizeof(colors[0]);++i) if(eq(v,names[i])){c={colors[i],1};return true;}
    return false;
}
struct Paint {
    Color fill{0,2}, stroke{0,0}; // unspecified fill follows the Material theme
    float sw=1;
    bool evenodd=false, hidden=false;
};
bool readPaint(char *tag,Paint &p) {
    if(!paint(style(tag,"fill"),p.fill)||!paint(style(tag,"stroke"),p.stroke))return false;
    Value v=style(tag,"stroke-width");
    if(v.p&&(!scalar(v,p.sw)||p.sw<0))return false;
    v=style(tag,"fill-rule");
    if(v.p)p.evenodd=eq(v,"evenodd");
    v=style(tag,"display");if(eq(v,"none"))p.hidden=true;
    v=style(tag,"visibility");if(eq(v,"hidden"))p.hidden=true;
    float a;
    if(scalar(style(tag,"opacity"),a)&&a<=0)p.hidden=true;
    if(scalar(style(tag,"fill-opacity"),a)&&a<=0)p.fill.kind=0;
    if(scalar(style(tag,"stroke-opacity"),a)&&a<=0)p.stroke.kind=0;
    return true;
}
struct Point {float x,y;};
Point add(Point a,Point b){return {a.x+b.x,a.y+b.y};}
Point lerp(Point a,Point b,float t){return {a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t};}
struct Edge {Point a,b; bool stroke;};
constexpr int MaxEdges=256;
struct Raster {
    Bitmap &out;
    Edge edges[MaxEdges];
    int count=0;
    float sx=0,ox=0,oy=0;
    bool addEdge(Point a,Point b,bool stroke=true) {
        if(count==MaxEdges)return false;
        a={a.x*sx+ox,a.y*sx+oy}; b={b.x*sx+ox,b.y*sx+oy};
        if(!isfinite(a.x)||!isfinite(a.y)||!isfinite(b.x)||!isfinite(b.y)||
           fabsf(a.x)>1e8f||fabsf(a.y)>1e8f||fabsf(b.x)>1e8f||fabsf(b.y)>1e8f)return false;
        edges[count++]={a,b,stroke};
        return true;
    }
    bool bezier(Point a,Point b,Point c,Point d) {
        Point last=a;
        for(int i=1;i<=8;++i){float t=i/8.0f;
            Point z=lerp(lerp(lerp(a,b,t),lerp(b,c,t),t),lerp(lerp(b,c,t),lerp(c,d,t),t),t);
            if(!addEdge(last,z))return false;last=z;
        }
        return true;
    }
    bool arc(Point a, Point b, float rx,float ry,float angle,bool large,bool sweep) {
        rx=fabsf(rx);ry=fabsf(ry);
        if(a.x==b.x&&a.y==b.y)return true;
        if(rx<=0||ry<=0)return addEdge(a,b);
        const float pi=3.14159265f, t=angle*pi/180, cs=cosf(t), sn=sinf(t);
        const float dx=(a.x-b.x)*0.5f,dy=(a.y-b.y)*0.5f;
        const float x=cs*dx+sn*dy,y=-sn*dx+cs*dy;
        float z=x*x/(rx*rx)+y*y/(ry*ry);
        if(!isfinite(z))return false;
        if(z>1){float u=sqrtf(z);rx*=u;ry*=u;z=1;}
        if(z<=0)return addEdge(a,b);
        float k=sqrtf(fmaxf(0,(1-z)/z));if(large==sweep)k=-k;
        float ux=k*rx*y/ry,uy=-k*ry*x/rx;
        float cx=cs*ux-sn*uy+(a.x+b.x)*0.5f,cy=sn*ux+cs*uy+(a.y+b.y)*0.5f;
        float start=atan2f((y-uy)/ry,(x-ux)/rx);
        float delta=atan2f((-y-uy)/ry,(-x-ux)/rx)-start;
        if(!isfinite(start)||!isfinite(delta)||!isfinite(cx)||!isfinite(cy))return false;
        if(sweep&&delta<0)delta+=2*pi;
        if(!sweep&&delta>0)delta-=2*pi;
        int n=(int)ceilf(fabsf(delta)*4);if(n<1)n=1;
        Point last=a;
        for(int j=1;j<=n;++j){float q=start+delta*j/n;
            Point v=j==n?b:Point{cx+rx*cs*cosf(q)-ry*sn*sinf(q),cy+rx*sn*cosf(q)+ry*cs*sinf(q)};
            if(!addEdge(last,v))return false;last=v;
        }
        return true;
    }
    void draw(const Paint &p) {
        float radius=p.sw*sx*0.5f;
        for(int y=0;y<Side;++y)for(int x=0;x<Side;++x){
            Point q{x+0.5f,y+0.5f};int winding=0;bool stroke=false;
            for(int j=0;j<count;++j) {
                const Edge &e=edges[j];
                Point a=e.a,b=e.b;
                if(p.fill.kind && ((a.y<=q.y&&b.y>q.y)||(b.y<=q.y&&a.y>q.y))){
                    if(a.x+(q.y-a.y)*(b.x-a.x)/(b.y-a.y)>q.x)winding+=b.y>a.y?1:-1;
                }
                if(!stroke&&p.stroke.kind&&radius>0&&e.stroke){
                    float dx=b.x-a.x,dy=b.y-a.y,len=dx*dx+dy*dy;
                    float t=len>0?((q.x-a.x)*dx+(q.y-a.y)*dy)/len:0;
                    t=fminf(1,fmaxf(0,t));dx=q.x-a.x-t*dx;dy=q.y-a.y-t*dy;
                    if(dx*dx+dy*dy<=radius*radius)stroke=true;
                }
            }
            Color c={0,0};
            if(p.fill.kind && (p.evenodd?(winding%2!=0):winding!=0))c=p.fill;
            if(stroke)c=p.stroke;
            if(c.kind){int i=y*Side+x;out.kind[i]=c.kind;out.color[i]=c.rgb;}
        }
        count=0;
    }
};
bool path(Raster &r,Value data) {
    if(!data.p)return false;
    Numbers n{data.p,data.p+data.n};
    Point cur{},start{},control{};
    bool open=false,first=true;char cmd=0,prev=0;
    while(n.more()){
        if(isalpha((unsigned char)*n.p))cmd=*n.p++;
        if(!cmd)return false;
        char u=toupper((unsigned char)cmd);bool relative=islower((unsigned char)cmd);
        if(first&&u!='M')return false;
        first=false;
        if(u=='Z'){
            if(!open||!r.addEdge(cur,start))return false;
            cur=start;open=false;cmd=0;prev=u;continue;
        }
        int count=u=='H'||u=='V'?1:u=='M'||u=='L'||u=='T'?2:u=='S'||u=='Q'?4:u=='C'?6:u=='A'?7:0;
        if(!count)return false;
        float v[7];for(int i=0;i<count;++i)if(!n.num(v[i]))return false;
        auto point=[&](int i){Point p{v[i],v[i+1]};return relative?add(cur,p):p;};
        if(u=='M'){
            if(open&&!r.addEdge(cur,start,false))return false;
            start=cur=point(0);open=true;cmd=relative?'l':'L';prev=u;continue;
        }
        if(!open){start=cur;open=true;}
        Point to=cur;
        if(u=='H')to.x=relative?cur.x+v[0]:v[0];
        else if(u=='V')to.y=relative?cur.y+v[0]:v[0];
        else if(u=='L')to=point(0);
        else if(u=='C'||u=='S'){
            Point c1=u=='C'?point(0):((prev=='C'||prev=='S')?Point{2*cur.x-control.x,2*cur.y-control.y}:cur);
            Point c2=point(u=='C'?2:0);to=point(u=='C'?4:2);
            if(!r.bezier(cur,c1,c2,to))return false;control=c2;
        }else if(u=='Q'||u=='T'){
            Point c=u=='Q'?point(0):((prev=='Q'||prev=='T')?Point{2*cur.x-control.x,2*cur.y-control.y}:cur);
            to=point(u=='Q'?2:0);
            if(!r.bezier(cur,lerp(cur,c,2.0f/3),lerp(to,c,2.0f/3),to))return false;control=c;
        }else if(u=='A'){
            if((v[3]!=0&&v[3]!=1)||(v[4]!=0&&v[4]!=1))return false;
            to=point(5);if(!r.arc(cur,to,v[0],v[1],v[2],v[3]!=0,v[4]!=0))return false;
        }
        if((u=='H'||u=='V'||u=='L')&&!r.addEdge(cur,to))return false;
        cur=to;prev=u;
    }
    return !first&&(!open||r.addEdge(cur,start,false));
}
bool shape(Raster &r,Value name,char *tag) {
    if(eq(name,"path"))return path(r,attr(tag,"d"));
    if(eq(name,"rect")) {
        float x=number(tag,"x"),y=number(tag,"y"),w=number(tag,"width"),h=number(tag,"height");
        if(w<=0||h<=0)return false;
        Point a{x,y},b{x+w,y},c{x+w,y+h},d{x,y+h};
        return r.addEdge(a,b)&&r.addEdge(b,c)&&r.addEdge(c,d)&&r.addEdge(d,a);
    }
    if(eq(name,"line"))return r.addEdge({number(tag,"x1"),number(tag,"y1")},{number(tag,"x2"),number(tag,"y2")});
    if(eq(name,"circle")||eq(name,"ellipse")){
        float x=number(tag,"cx"),y=number(tag,"cy"),rx=number(tag,"r"),ry=rx;
        if(eq(name,"ellipse")){rx=number(tag,"rx");ry=number(tag,"ry");}
        if(rx<=0||ry<=0)return false;
        Point last{x+rx,y};
        for(int i=1;i<=24;++i){float t=6.2831853f*i/24;
            Point p{i==24?x+rx:x+rx*cosf(t),i==24?y:y+ry*sinf(t)};
            if(!r.addEdge(last,p))return false;last=p;
        }
        return true;
    }
    if(eq(name,"polygon")||eq(name,"polyline")){
        Value v=attr(tag,"points");if(!v.p)return false;
        Numbers n{v.p,v.p+v.n};Point first,last;
        if(!n.num(first.x)||!n.num(first.y))return false;last=first;
        while(n.more()){Point p;if(!n.num(p.x)||!n.num(p.y)||!r.addEdge(last,p))return false;last=p;}
        return r.addEdge(last,first,eq(name,"polygon"));
    }
    return false;
}
}
bool rasterize(char *svg,size_t length,Bitmap &out){
    if(!svg||!length||length>MaxInput||memchr(svg,0,length)!=nullptr||svg[length]!=0)return false;
    memset(&out,0,sizeof(out));
    // Keep temporary geometry off the ESP32 loop stack, and free it on every error.
    Raster *rp=(Raster*)malloc(sizeof(Raster));
    if(!rp)return false;
    // Raster stores only POD and a reference; placement construction initializes the view.
    new (rp) Raster{out};
    Raster &r=*rp;
    auto parse=[&](){
        Paint paints[9];int depth=0,shapes=0;bool root=false,closed=false;
        char *p=svg;
        while((p=strchr(p,'<'))){
            if(!strncmp(p,"<!--",4)){char *e=strstr(p+4,"-->");if(!e)return false;p=e+3;continue;}
            if(!strncmp(p,"<?",2)){char *e=strstr(p+2,"?>");if(!e)return false;p=e+2;continue;}
            ++p;bool closing=*p=='/';if(closing)++p;
            char *e=p;char q=0;
            while(*e){if(q){if(*e==q)q=0;}else if(*e=='\''||*e=='"')q=*e;else if(*e=='>')break;++e;}
            if(!*e)return false;
            char *end=e;while(end>p&&isspace((unsigned char)end[-1]))--end;
            bool selfClose=end>p&&end[-1]=='/';
            // Attribute scanner uses NUL; restore the delimiter even on failure.
            struct Guard{char *p;~Guard(){*p='>';}} guard{e};*e=0;
            char *a=p;while(isName(*a))++a;Value name{p,(size_t)(a-p)};
            if(!name.n||closed)return false;
            if(closing){
                if(eq(name,"g")){if(depth<=1)return false;--depth;}
                else if(eq(name,"svg")){if(depth!=1)return false;depth=0;closed=true;}
                // Shapes may use explicit closing tags; no nested content is rendered.
                else if(!eq(name,"path")&&!eq(name,"rect")&&!eq(name,"line")&&!eq(name,"circle")&&
                        !eq(name,"ellipse")&&!eq(name,"polygon")&&!eq(name,"polyline")&&!eq(name,"title")&&!eq(name,"desc"))return false;
            }else if(eq(name,"svg")){
                if(root||selfClose)return false;
                Value vb=attr(p,"viewBox");float x=0,y=0,w=0,h=0;
                if(vb.p){
                    Numbers n{vb.p,vb.p+vb.n};
                    if(!n.num(x)||!n.num(y)||!n.num(w)||!n.num(h)||n.more())return false;
                }else{w=number(p,"width",24);h=number(p,"height",24);}
                if(w<0.001f||h<0.001f)return false;
                r.sx=(Side-2)/fmaxf(w,h);r.ox=(Side-w*r.sx)*0.5f-x*r.sx;r.oy=(Side-h*r.sx)*0.5f-y*r.sx;
                if(attr(p,"transform").p||!readPaint(p,paints[1]))return false;
                root=true;depth=1;
            }else if(eq(name,"g")){
                if(depth<1||depth==8||attr(p,"transform").p)return false;
                paints[depth+1]=paints[depth];if(!readPaint(p,paints[depth+1]))return false;
                if(!selfClose)++depth;
            }else if(eq(name,"title")||eq(name,"desc")){
                if(!root)return false;
            }else{
                if(depth<1||++shapes>48||attr(p,"transform").p)return false;
                Paint paint=paints[depth];if(!readPaint(p,paint))return false;
                if(!shape(r,name,p))return false;
                if(!paint.hidden)r.draw(paint);else r.count=0;
            }
            p=e+1;
        }
        if(!closed||!shapes)return false;
        for(uint8_t k:out.kind)if(k)return true;
        return false;
    };
    bool ok=parse();free(rp);return ok;
}
}
