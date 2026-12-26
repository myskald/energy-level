#include "panel.h"
#include "taskbar.h"
#include <stdio.h>

namespace energy {
namespace {
using Color = COLORREF;
template<size_t N, class... Args>
void format(wchar_t (&out)[N], const wchar_t* fmt, Args... args) {
    swprintf(out,N,fmt,args...);
}
struct Palette {
    Color background, primary, secondary, line, track, accent, warning, hover;
};
constexpr Color YandiYing=RGB(216,242,77);  // 研砥荧 #D8F24D
constexpr Color Coral=RGB(255,142,114);    // #FF8E72
constexpr Palette dark{
    RGB(10,10,12), RGB(244,244,246), RGB(165,166,175), RGB(39,39,44),
    RGB(48,48,54), YandiYing, Coral, RGB(32,32,37)};
// Deeper versions of the same hues for text on a light Windows background.
constexpr Palette light{
    RGB(250,250,251), RGB(25,25,28), RGB(93,95,104), RGB(224,225,229),
    RGB(222,223,227), RGB(85,101,0), RGB(177,57,31), RGB(232,232,236)};
constexpr int EarY=16, MouseY=72, MeterX=69, MeterWidth=Width-16-MeterX;
constexpr int FooterY=148, RefreshX=268, MoreX=306;
Color mix(Color c1, Color c2, int a) {
    int b = 100-a;
    return RGB((GetRValue(c1)*a + GetRValue(c2)*b)/100,
               (GetGValue(c1)*a + GetGValue(c2)*b)/100,
               (GetBValue(c1)*a + GetBValue(c2)*b)/100);
}

struct Surface {
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ previous;
    Surface(HDC target, int w, int h) {
        dc = CreateCompatibleDC(target);
        bitmap = CreateCompatibleBitmap(target, w, h);
        previous = SelectObject(dc, bitmap);
    }
    ~Surface() {
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
    }
};

// Draw small paths on a transient supersampled GDI surface. Text is drawn
// afterwards at the native resolution so it stays crisp at fractional DPI.
struct Art {
    HDC dc;
    UINT dpi;
    int p(int n) const { return px(n,dpi); }
    void box(int x, int y, int w, int h, int radius, Color fill) const {
        auto oldBrush = SelectObject(dc, GetStockObject(DC_BRUSH));
        auto oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
        SetDCBrushColor(dc,fill);
        RoundRect(dc,p(x),p(y),p(x+w)+1,p(y+h)+1,p(radius*2),p(radius*2));
        SelectObject(dc,oldBrush);
        SelectObject(dc,oldPen);
    }
    void dot(int x, int y, int radius, Color color) const {
        box(x-radius,y-radius,2*radius,2*radius,radius,color);
    }
    void path(const POINT* pts, int n, Color col, int width, bool curve = false) const {
        POINT points[20];
        if (n<2 || n>20) return;
        for(int i=0;i<n;++i) points[i]={p(pts[i].x),p(pts[i].y)};
        auto pen=CreatePen(PS_SOLID,p(width),col);
        auto old=SelectObject(dc,pen);
        if (curve) PolyBezier(dc,points,n);
        else Polyline(dc,points,n);
        SelectObject(dc,old);
        DeleteObject(pen);
    }
    void device(bool mouse, int y, Color c, Color bg) const {
        box(16,y,40,40,12,bg);
        if (mouse) {
            box(28,y+8,16,24,8,c);
            box(30,y+10,12,20,6,bg);
            box(35,y+12,2,5,1,c);
        } else {
            POINT top[]{{25,y+23},{25,y+3},{47,y+3},{47,y+23}};
            path(top,4,c,2,true);
            box(24,y+19,7,12,4,c);
            box(41,y+19,7,12,4,c);
            box(26,y+21,3,8,2,bg);
            box(43,y+21,3,8,2,bg);
        }
    }
    void refresh(Color ink) const {
        constexpr int x=RefreshX, y=FooterY;
        POINT arc[]{{x-7,y-2},{x-5,y-9},{x+4,y-9},{x+7,y-2}};
        POINT bottom[]{{x+7,y+2},{x+5,y+9},{x-4,y+9},{x-7,y+2}};
        POINT a[]{{x+2,y-2},{x+7,y-2},{x+7,y-7}};
        POINT b[]{{x-2,y+2},{x-7,y+2},{x-7,y+7}};
        path(arc,4,ink,2,true); path(bottom,4,ink,2,true);
        path(a,3,ink,2); path(b,3,ink,2);
    }
};

void text(HDC dc, UINT dpi, const wchar_t* s, RECT logical, int size, int weight, Color color,
          bool right = false, const wchar_t* face = L"Microsoft YaHei UI") {
    RECT box{px(logical.left,dpi),px(logical.top,dpi),px(logical.right,dpi),px(logical.bottom,dpi)};
    auto font=CreateFontW(-px(size,dpi),0,0,0,weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,face);
    auto old=SelectObject(dc,font);
    SetTextColor(dc,color);
    SetBkMode(dc,TRANSPARENT);
    DrawTextW(dc,s,-1,&box,DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX|DT_END_ELLIPSIS|(right ? DT_RIGHT : DT_LEFT));
    SelectObject(dc,old);
    DeleteObject(font);
}

const wchar_t* stateText(Status status) {
    switch(status) {
    case Status::Pending: return L"正在读取";
    case Status::Charging: return L"充电中";
    case Status::ExternalPower: return L"已接电";
    case Status::Disconnected: return L"休眠或离线";
    case Status::Missing: return L"未插入接收器";
    case Status::Unverified: return L"接口或版本不匹配";
    case Status::Busy: return L"设备忙";
    case Status::NoReply: return L"设备未响应";
    default: return L"电量未知";
    }
}

Color levelColor(int percent, const Palette& t) {
    if (percent<0) return t.secondary;
    return percent<=20 ? t.warning : t.accent;
}

Color levelColor(const Item& item, const Palette& t) {
    return levelColor(item.now.valid()?item.now.level:-1,t);
}

void drawRow(const Art& g, const Item& item, bool mouse, int y, const Palette& t) {
    Color c = levelColor(item,t);
    g.device(mouse,y,c,mix(c,t.background,12));
    g.box(MeterX,y+29,MeterWidth,6,3,t.track);
    if (item.now.valid() && item.now.level > 0) {
        int width = MulDiv(MeterWidth,item.now.level,100);
        if(width < 6) width=6;
        g.box(MeterX,y+29,width,6,3,c);
    }
}

void writeRow(HDC dc, UINT dpi, const Item& item, bool mouse, int y, const Palette& t) {
    text(dc,dpi,mouse?L"Finalmouse UltralightX":L"MCHOSE G9 Pro",
         {MeterX,y-1,243,y+23},15,600,t.primary,false,L"Segoe UI");
    wchar_t level[20] = L"–";
    auto val = item.now;
    if (val.valid()) format(level,L"%d%%",val.level);
    else if (val.state==Status::Charging || val.state==Status::ExternalPower) format(level,L"+");
    text(dc,dpi,level,{244,y-5,Width-15,y+25},20,600,levelColor(item,t),true,L"Segoe UI");
}
} // namespace

RECT buttonRect(int id, UINT dpi) {
    const int cx=id==Refresh ? RefreshX : MoreX;
    RECT rc{cx-16,FooterY-16,cx+16,FooterY+16};
    return {px(rc.left,dpi),px(rc.top,dpi),px(rc.right,dpi),px(rc.bottom,dpi)};
}

bool lightTheme(bool system) {
    DWORD value=0,size=sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 system ? L"SystemUsesLightTheme" : L"AppsUseLightTheme", RRF_RT_REG_DWORD,
                 nullptr, &value, &size);
    return value!=0;
}

void drawPanel(HDC dc,int w,int h,UINT dpi,bool lightMode,const Snapshot& s,
               int hover,int focus,bool updating) {
    const Palette& t=lightMode?light:dark;
    if (w>0 && h>0) {
        Surface buffer(dc,w,h);
        const int ss = dpi >= 192 ? 2 : 3;
        Surface high(dc,w*ss,h*ss);
        Art g{high.dc,dpi*ss};
        g.box(0,0,Width+1,Height+1,0,t.background);
        for (int i=Refresh;i<=More;++i) {
            auto r=buttonRect(i,96);
            if (hover==i || focus==i)
                g.box(r.left,r.top,r.right-r.left,r.bottom-r.top,9,t.hover);
        }
        for(int x=MoreX-7;x<=MoreX+7;x+=7) g.dot(x,FooterY,2,hover==More?t.primary:t.secondary);
        g.box(16,126,Width-32,1,0,t.line);
        drawRow(g,s.headset,false,EarY,t);
        drawRow(g,s.displayedMouse(),true,MouseY,t);
        g.refresh(updating?t.accent:(hover==Refresh?t.primary:t.secondary));
        SetStretchBltMode(buffer.dc,HALFTONE);
        SetBrushOrgEx(buffer.dc,0,0,nullptr);
        StretchBlt(buffer.dc,0,0,w,h,high.dc,0,0,w*ss,h*ss,SRCCOPY);
        writeRow(buffer.dc,dpi,s.headset,false,EarY,t);
        writeRow(buffer.dc,dpi,s.displayedMouse(),true,MouseY,t);
        wchar_t foot[64]{};
        if (updating) format(foot,L"正在更新…");
        else format(foot,L"%02d:%02d:%02d 更新",s.time.wHour,s.time.wMinute,s.time.wSecond);
        text(buffer.dc,dpi,foot,{16,FooterY-16,238,FooterY+16},12,400,t.secondary);
        BitBlt(dc,0,0,w,h,buffer.dc,0,0,SRCCOPY);
    }
}

void paintPanel(HWND window, const Snapshot& s, int hover, int focus, bool updating) {
    PAINTSTRUCT ps{};
    HDC dc=BeginPaint(window,&ps);
    RECT rc{};
    GetClientRect(window,&rc);
    drawPanel(dc,rc.right,rc.bottom,GetDpiForWindow(window),lightTheme(false),s,hover,focus,updating);
    EndPaint(window,&ps);
}

void buildTip(wchar_t (&tip)[128], const Snapshot& data) {
    wchar_t hs[32]{}, ms[32]{};
    const auto& mouse=data.displayedMouse().now;
    if (mouse.valid()) format(ms,L"%d%%",mouse.level);
    else format(ms,L"%ls",stateText(mouse.state));
    if (data.headset.now.valid()) format(hs,L"%d%%",data.headset.now.level);
    else format(hs,L"%ls",stateText(data.headset.now.state));
    format(tip,L"MCHOSE G9 Pro  ·  %ls\nFinalmouse UltralightX  ·  %ls",hs,ms);
}

// Render the number at 4x, then convert its luminance to premultiplied alpha.
// The shell can reuse the resulting icon on any wallpaper or taskbar.
HICON makeIcon(const Snapshot& data, int size) {
    const int level=lowest(data.displayedMouse().now,data.headset.now);
    wchar_t label[8]{};
    if (level>=0) format(label,L"%d",level);
    else if (data.mouse.now.state==Status::Charging || data.headset.now.state==Status::ExternalPower)
        format(label,L"+");
    else format(label,L"–");
    const Palette& t=lightTheme(true)?light:dark;
    Color ink=levelColor(level,t);
    constexpr int ss=4;
    const int big=ss*size;
    auto dc=CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    auto& hdr=info.bmiHeader;
    hdr.biSize=sizeof(hdr);
    hdr.biWidth=big;
    hdr.biHeight=-big;
    hdr.biPlanes=1;
    hdr.biBitCount=32;
    hdr.biCompression=BI_RGB;
    DWORD *pixels=nullptr, *rgba=nullptr;
    HBITMAP src=CreateDIBSection(dc,&info,DIB_RGB_COLORS,(void**)&pixels,nullptr,0);
    hdr.biWidth=size;
    hdr.biHeight=-size;
    HBITMAP dst=CreateDIBSection(dc,&info,DIB_RGB_COLORS,(void**)&rgba,nullptr,0);
    HICON icon=nullptr;
    if (pixels && rgba) {
        auto old=SelectObject(dc,src);
        PatBlt(dc,0,0,big,big,BLACKNESS);
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,RGB(255,255,255));
        auto font=CreateFontW(-big*86/100,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,
                              DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,
                              ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        auto prev=SelectObject(dc,font);
        RECT r{0,-big/4,big,big+big/4};
        if (level==100) {
            // A small, full battery stays readable even at 16 physical pixels.
            Art g{dc,UINT(big*6)};
            g.box(0,4,14,8,2,RGB(255,255,255));
            g.box(15,6,1,4,1,RGB(255,255,255));
        } else DrawTextW(dc,label,-1,&r,DT_SINGLELINE|DT_CENTER|DT_VCENTER|DT_NOCLIP);
        SelectObject(dc,prev);
        SelectObject(dc,old);
        DeleteObject(font);
        GdiFlush();
        for(int y=0;y<size;++y) for(int x=0;x<size;++x) {
            DWORD a=0;
            for(int i=0;i<ss;++i) for(int j=0;j<ss;++j)
                a+=pixels[(y*ss+i)*big+x*ss+j]&255;
            a/=ss*ss;
            rgba[y*size+x]=(a<<24)|((a*GetRValue(ink)/255)<<16)|
                           ((a*GetGValue(ink)/255)<<8)|(a*GetBValue(ink)/255);
        }
        HBITMAP mask=CreateBitmap(size,size,1,1,nullptr);
        ICONINFO ii{TRUE,0,0,mask,dst};
        icon=CreateIconIndirect(&ii);
        DeleteObject(mask);
    }
    DeleteObject(src);
    DeleteObject(dst);
    DeleteDC(dc);
    return icon;
}

// Accumulate coverage at 4x and tint it with premultiplied alpha. This keeps
// the taskbar's actual background visible, including its transparency.
HBITMAP drawStrip(const Snapshot& s, UINT dpi, bool lightMode) {
    constexpr int ss=4;
    const int w=px(StripWidth,dpi), h=px(StripHeight,dpi);
    const int wide=w*ss, high=h*ss;
    HDC dc=CreateCompatibleDC(nullptr);
    if (!dc) return nullptr;
    BITMAPINFO bi{};
    auto& hdr=bi.bmiHeader;
    hdr.biSize=sizeof(hdr);
    hdr.biWidth=wide;
    hdr.biHeight=-high;
    hdr.biPlanes=1;
    hdr.biBitCount=32;
    DWORD *coverage=nullptr, *pixels=nullptr;
    HBITMAP src=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,(void**)&coverage,nullptr,0);
    hdr.biWidth=w;
    hdr.biHeight=-h;
    HBITMAP out=CreateDIBSection(dc,&bi,DIB_RGB_COLORS,(void**)&pixels,nullptr,0);
    if (!src || !out) {
        if (src) DeleteObject(src);
        if (out) DeleteObject(out);
        DeleteDC(dc);
        return nullptr;
    }
    auto old=SelectObject(dc,src);
    PatBlt(dc,0,0,wide,high,BLACKNESS);
    const auto& t=lightMode?light:dark;
    const auto& mouse=s.displayedMouse();
    const Color white=RGB(255,255,255);
    const UINT scale=dpi*ss;
    Art art{dc,scale};
    POINT band[]{{3,17},{3,2},{21,2},{21,17}};
    art.path(band,4,white,2,true);
    for (int x=2;x<=16;x+=14) {
        art.box(x,13,6,9,3,white);
        art.box(x+2,15,2,5,1,0);
    }
    art.box(80,5,14,18,7,white);
    art.box(82,7,10,14,5,0);
    art.box(86,8,2,4,1,white);
    art.box(69,7,1,14,0,RGB(110,110,110));
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,white);
    auto font=CreateFontW(-px(15,scale),0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,
                          OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,
                          DEFAULT_PITCH,L"Segoe UI");
    auto previous=SelectObject(dc,font);
    auto number=[&](const Item& item,int x) {
        wchar_t str[8]=L"–";
        auto v=item.now;
        if (v.valid()) format(str,L"%d%%",v.level);
        else if (v.state==Status::Charging || v.state==Status::ExternalPower) format(str,L"+");
        RECT r{px(x,scale),-ss,px(x+40,scale),high};
        DrawTextW(dc,str,-1,&r,DT_SINGLELINE|DT_VCENTER|DT_LEFT|DT_NOPREFIX);
    };
    number(s.headset,27);
    number(mouse,100);
    SelectObject(dc,previous);
    DeleteObject(font);
    SelectObject(dc,old);
    GdiFlush();
    const Color headInk=levelColor(s.headset,t), mouseInk=levelColor(mouse,t);
    const int left=px(68,dpi),right=px(71,dpi);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        DWORD a=0;
        for (int row=0;row<ss;++row) for (int col=0;col<ss;++col)
            a+=coverage[(y*ss+row)*wide+x*ss+col]&255;
        a/=ss*ss;
        Color ink=x<left?headInk:(x>=right?mouseInk:t.secondary);
        pixels[y*w+x]=(a<<24)|((a*GetRValue(ink)/255)<<16)|
                      ((a*GetGValue(ink)/255)<<8)|(a*GetBValue(ink)/255);
    }
    DeleteObject(src);
    DeleteDC(dc);
    return out;
}
} // namespace energy
