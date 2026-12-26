#include "../src/panel.h"
#include "../src/taskbar.h"
#include <stdio.h>
using namespace energy;
int main(int argc, char** argv) {
    int checks = 0;
#define CHECK(test) do { if (!(test)) { fprintf(stderr, "Failed at line %d: %s\n",__LINE__,#test); return 1; } ++checks; } while (0)
    Packet g9{0x55,0x65,0x14,2};
    CHECK(headsetReading(g9).level == 20);
    g9[3] = 0x1a;
    CHECK(headsetReading(g9).state == Status::Disconnected);
    g9[3] = 3;
    CHECK(!headsetReading(g9).valid());
    int unknowns[] = {0, 1, 4, 88, 255};
    for (int status : unknowns) {
        g9[3] = (uint8_t)status;
        CHECK(!headsetReading(g9).valid());
    }
    g9[3] = 2;
    g9[2] = 0;
    CHECK(!headsetReading(g9).valid());
    g9[2] = 101;
    CHECK(!headsetReading(g9).valid());
    g9[1] = 0x0a;
    CHECK(headsetReading(g9).state == Status::Disconnected);
    Packet volt{5,4,5,2,0xbc,0x0f};
    CHECK(mouseField(volt,Voltage) == 4028);
    CHECK(mouseField(volt,Charge) == -1);
    volt[1] = 3;
    CHECK(mouseField(volt,Voltage) == -1);
    CHECK(estimate(4028) == 63 && estimate(4012) == 61 && estimate(3996) == 60);
    CHECK(estimate(4380) == 100 && estimate(3880) == 50 && estimate(3000) == 0);
    CHECK(estimate(0) == -1 && estimate(5000) == -1);
    CHECK(estimate(4381)==100 && estimate(4500)==100);
    CHECK(estimate(4501)==-1 && estimate(65535)==-1);
    for(int i=3000; i<4500; i++) CHECK(estimate(i) <= estimate(i+1));
    // Recorded after waking this receiver: online, 4388 mV, not charging.
    const Packet up{5,3,0x24,1,1}, fullVolt{5,4,5,2,0x24,0x11}, unplugged{5,3,0x25,1,0};
    const int mv=mouseField(fullVolt,Voltage);
    CHECK(mv==4388);
    Snapshot wake;
    wake.recordMouse({Status::Disconnected},1);
    wake.recordMouse(mouseReading(mouseField(up,Link),mv,mouseField(unplugged,Charge)),2);
    CHECK(wake.displayedMouse().now.valid() && wake.displayedMouse().now.level==100);
    wake.recordMouse({Status::Disconnected},3);
    CHECK(wake.displayedMouse().now.level==100 && wake.displayedMouse().checked==2);
    CHECK(mouseReading(0,mv,0).state==Status::Disconnected);
    CHECK(mouseReading(1,mv,1).state==Status::Charging);
    CHECK(mouseReading(0,4020,0).state == Status::Disconnected);
    CHECK(!mouseReading(1,4030,1).valid());
    CHECK(!mouseReading(2,4028,0).valid());
    CHECK(!mouseReading(1,4028,3).valid());
    CHECK(lowest(mouseReading(1,4028,0),{Status::Battery,20}) == 20);
    CHECK(lowest(mouseReading(0,4028,0),{Status::Battery,60}) == 60);
    CHECK(lowest(mouseReading(0,4028,0),{Status::NoReply}) == -1);
    // Interleave passive sleep events with the same disconnected result
    // returned by manual and timer-driven refreshes.
    Snapshot state;
    state.headset.now = {Status::Battery,80};
    state.recordMouse(mouseReading(0,4020,0),10);
    CHECK(!state.displayedMouse().now.valid());
    state.recordMouse(mouseReading(1,4028,0),20);
    CHECK(state.displayedMouse().now.level == 63);
    state.recordMouse({Status::Disconnected},30);
    CHECK(state.mouse.now.state == Status::Disconnected && !state.mouse.now.valid());
    CHECK(state.displayedMouse().now.level == 63);
    state.recordMouse(mouseReading(0,3996,0),40);
    CHECK(state.displayedMouse().now.level == 63 && state.displayedMouse().checked == 20);
    CHECK(lowest(state.displayedMouse().now,state.headset.now) == 63);
    wchar_t tip[128]{};
    buildTip(tip,state);
    CHECK(!wcscmp(tip,L"MCHOSE G9 Pro  ·  80%\nFinalmouse UltralightX  ·  63%"));
    state.recordMouse(mouseReading(1,3996,0),50);
    CHECK(state.displayedMouse().now.level == 60);
    buildTip(tip,state);
    CHECK(!wcscmp(tip,L"MCHOSE G9 Pro  ·  80%\nFinalmouse UltralightX  ·  60%"));
    state.recordMouse({Status::Disconnected},60);
    CHECK(state.displayedMouse().now.level == 60);
    const Status invalidators[] = {Status::Missing, Status::Unverified, Status::Charging};
    for (Status clear : invalidators) {
        state.recordMouse(mouseReading(1,3996,0),70);
        state.recordMouse({clear},80);
        CHECK(!state.displayedMouse().now.valid());
        state.recordMouse({Status::Disconnected},90);
        CHECK(!state.displayedMouse().now.valid());
    }
    state.recordMouse(mouseReading(1,3000,0),100);
    state.recordMouse({Status::Disconnected},110);
    CHECK(state.displayedMouse().now.valid() && state.displayedMouse().now.level==0);
    CHECK(!targetInterface(L"\\\\?\\hid#vid_3151&pid_502f&mi_00#"));
    CHECK(targetInterface(L"\\\\?\\hid#VID_361D&PID_0100&Col02#"));
    // Centered Windows 11 layout, with the task buttons extending beyond ReBar.
    const RECT bar{0,1032,1920,1080}, start{540,1032,585,1080};
    const RECT buttons{540,1032,1249,1080}, tray{1631,1032,1920,1080};
    RECT r{};
    CHECK(fitStrip(bar,start,buttons,tray,96,r));
    CHECK(r.left==1475 && r.right==1615 && r.top==1042 && r.bottom==1070);
    // A wider tray crowds the reflected button area. Use the gap after Widgets.
    CHECK(fitStrip(bar,start,buttons,{1530,1032,1920,1080},96,r));
    CHECK(r.left==384 && r.right==524);
    CHECK(fitStrip(bar,start,{540,1032,1470,1080},tray,96,r) && r.right<=start.left-16);
    CHECK(!fitStrip(bar,{320,1032,365,1080},buttons,tray,96,r));
    CHECK(!fitStrip(bar,start,buttons,{},96,r));
    CHECK(!fitStrip({0,1060,1920,1080},start,buttons,tray,96,r));
    CHECK(!fitStrip(bar,start,buttons,tray,0,r));
    CHECK(fitStrip({-2880,-72,0,0},{-2070,-72,-2002,0},{-2070,-72,-1006,0},
                   {-434,-72,0,0},144,r));
    CHECK(r.left==-668 && r.right==-458 && r.top==-57 && r.bottom==-15);
    // The panel and strip must switch palettes at the same threshold.
    Snapshot contrast;
    contrast.headset.now={Status::Battery,20};
    contrast.recordMouse({Status::Battery,21},10);
    HDC canvas=CreateCompatibleDC(nullptr);
    BITMAPINFO spec{};
    spec.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    spec.bmiHeader.biWidth=Width;
    spec.bmiHeader.biHeight=-Height;
    spec.bmiHeader.biPlanes=1;
    spec.bmiHeader.biBitCount=32;
    void* bits=nullptr;
    HBITMAP panel=CreateDIBSection(canvas,&spec,DIB_RGB_COLORS,&bits,nullptr,0);
    CHECK(canvas && panel && bits);
    auto prev=SelectObject(canvas,panel);
    drawPanel(canvas,Width,Height,96,false,contrast,0,0,false);
    CHECK(GetPixel(canvas,10,10)==RGB(10,10,12));
    CHECK(GetPixel(canvas,84,48)==RGB(255,142,114));
    CHECK(GetPixel(canvas,84,104)==RGB(216,242,77));
    SelectObject(canvas,prev);
    DeleteObject(panel);
    DeleteDC(canvas);
    const UINT scales[]={96,120,144,192};
    for (auto dpi:scales) {
        for (int mode=0;mode<2;++mode) {
            Snapshot snap;
            snap.headset.now={Status::Battery,mode?100:20};
            snap.recordMouse({Status::Battery,mode?100:59},10);
            HBITMAP image=drawStrip(snap,dpi,mode!=0);
            DIBSECTION dib{};
            CHECK(image && GetObjectW(image,sizeof(dib),&dib)==sizeof(dib));
            auto& bmp=dib.dsBm;
            CHECK(bmp.bmWidth==px(StripWidth,dpi) && bmp.bmHeight==px(StripHeight,dpi));
            CHECK(bmp.bmBits && bmp.bmBitsPixel==32 && bmp.bmWidthBytes==bmp.bmWidth*4);
            auto pixels=static_cast<DWORD*>(bmp.bmBits);
            int visible[4]{}, solid[4]{};
            // DIB pixels use ARGB order. Check the two icons and numbers separately.
            DWORD headsetInk=mode?0xFF556500u:0xFFFF8E72u;
            DWORD mouseInk=mode?0xFF556500u:0xFFD8F24Du;
            bool alpha=true, edges=true;
            for (int y=0;y<bmp.bmHeight;++y) for (int x=0;x<bmp.bmWidth;++x) {
                auto p=pixels[y*bmp.bmWidth+x], a=p>>24;
                if (GetRValue(p)>a || GetGValue(p)>a || GetBValue(p)>a) alpha=false;
                if (p && (!x || !y || x==bmp.bmWidth-1 || y==bmp.bmHeight-1)) edges=false;
                int part=x<px(25,dpi)?0:x<px(68,dpi)?1:x<px(97,dpi)?2:3;
                if (a>128) ++visible[part];
                if (p==(part<2?headsetInk:mouseInk)) ++solid[part];
            }
            CHECK(alpha && edges);
            CHECK(visible[0]>50 && visible[1]>50 && visible[2]>50 && visible[3]>50);
            CHECK(solid[0] && solid[1] && solid[2] && solid[3]);
            snap.recordMouse({Status::Disconnected},20);
            HBITMAP asleep=drawStrip(snap,dpi,mode!=0);
            BITMAP cached{};
            CHECK(asleep && GetObjectW(asleep,sizeof(cached),&cached)==sizeof(cached));
            CHECK(!memcmp(bmp.bmBits,cached.bmBits,bmp.bmWidthBytes*bmp.bmHeight));
            DeleteObject(asleep);
            DeleteObject(image);
        }
    }
    printf("PASS: %d protocol, display and layout checks\n",checks);
    if (argc == 2 && !strcmp(argv[1], "--devices")) {
        auto s = readOnce();
        auto print = [](const char* name, Item item) {
            auto val = item.now;
            printf("%s: status=%d, level=%d, mv=%d\n", name, (int)val.state,val.level,val.mv);
        };
        print("ULX",s.mouse);
        print("G9 Pro",s.headset);
        return (s.mouse.now.state == Status::NoReply || s.headset.now.state == Status::NoReply) ? 2 : 0;
    }
    return 0;
}
