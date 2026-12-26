#include "taskbar.h"
#include "panel.h"
#include <wchar.h>

namespace energy {
namespace {
constexpr wchar_t StripClass[] = L"Energy.Peripherals.80DA229D.Taskbar";
constexpr UINT CheckNow=WM_APP+12;
constexpr UINT_PTR LayoutTimer=1, SettleTimer=2;
HWND strip=nullptr;
HWINEVENTHOOK foregroundEvent=nullptr;
Snapshot values;
bool enabled=false, dirty=true;
UINT lastDpi=0;
RECT previous{};

bool childBounds(HWND parent, const wchar_t* cls, RECT& bounds) {
    HWND child=FindWindowExW(parent,nullptr,cls,nullptr);
    return child && GetWindowRect(child,&bounds) && !IsRectEmpty(&bounds);
}

bool occupiedByFullscreen(HWND taskbar, const RECT& monitor) {
    HWND top=GetForegroundWindow();
    if (!top || top==taskbar || IsIconic(top) || !IsWindowVisible(top) ||
        top==GetShellWindow() || top==GetDesktopWindow()) return false;
    RECT bounds{};
    if (!GetWindowRect(top,&bounds) || bounds.top>monitor.top || bounds.left>monitor.left ||
        bounds.right<monitor.right || bounds.bottom<monitor.bottom) return false;
    wchar_t cls[40]{};
    GetClassNameW(top,cls,40);
    return wcscmp(cls,L"WorkerW")!=0 && wcscmp(cls,L"Progman")!=0;
}

bool findSpace(RECT& target, UINT& dpi) {
    HWND bar=FindWindowW(L"Shell_TrayWnd",nullptr);
    RECT bounds{},start{},buttons{},tray{};
    if (!bar || !IsWindowVisible(bar) || !GetWindowRect(bar,&bounds)) return false;
    MONITORINFO screen{};
    screen.cbSize=sizeof(screen);
    if (!GetMonitorInfoW(MonitorFromWindow(bar,MONITOR_DEFAULTTOPRIMARY),&screen)) return false;
    const RECT& m=screen.rcMonitor;
    // Never place pixels above the taskbar, over an auto-hidden bar, or inside
    // the usable desktop. A different shell layout falls back to the tray.
    if (bounds.top<screen.rcWork.bottom || bounds.bottom<m.bottom-2 || bounds.bottom>m.bottom+2 ||
        bounds.left<m.left-2 || bounds.right>m.right+2 || occupiedByFullscreen(bar,m)) return false;
    if (!childBounds(bar,L"Start",start) || !childBounds(bar,L"ReBarWindow32",buttons) ||
        !childBounds(bar,L"TrayNotifyWnd",tray)) return false;
    dpi=GetDpiForWindow(bar);
    if (!fitStrip(bounds,start,buttons,tray,dpi,target)) return false;
    int y=(target.top+target.bottom)/2;
    // Menus, shell popups and other apps covering the bar take precedence.
    const int xs[]={int(target.left+1),int((target.left+target.right)/2),int(target.right-1)};
    for (int x:xs) {
        HWND under=WindowFromPoint(POINT{x,y});
        if (!under || (under!=strip && GetAncestor(under,GA_ROOT)!=bar)) return false;
    }
    return true;
}

void conceal() {
    if (strip && IsWindowVisible(strip)) ShowWindow(strip,SW_HIDE);
}

void layout() {
    RECT r{};
    UINT dpi=0;
    if (!enabled || !strip || !findSpace(r,dpi)) { conceal(); return; }
    bool moved=!EqualRect(&r,&previous);
    bool showing=IsWindowVisible(strip)!=FALSE;
    if (dirty || lastDpi!=dpi) {
        HBITMAP image=drawStrip(values,dpi,lightTheme(true));
        if (!image) { conceal(); return; }
        HDC dc=CreateCompatibleDC(nullptr);
        auto old=SelectObject(dc,image);
        BLENDFUNCTION blend{AC_SRC_OVER,0,255,AC_SRC_ALPHA};
        POINT at{r.left,r.top}, origin{};
        SIZE size{r.right-r.left,r.bottom-r.top};
        BOOL ok=UpdateLayeredWindow(strip,nullptr,&at,&size,dc,&origin,0,&blend,ULW_ALPHA);
        SelectObject(dc,old);
        DeleteDC(dc);
        DeleteObject(image);
        if (!ok) { conceal(); return; }
        dirty=false;
        lastDpi=dpi;
    }
    // Explorer moves its taskbar up the z-order when the user interacts with
    // it. Restore only when the bar itself is in front, without taking focus.
    bool behind=false;
    if (showing && !moved) {
        HWND bar=FindWindowW(L"Shell_TrayWnd",nullptr);
        HWND w=GetWindow(strip,GW_HWNDPREV);
        // Limit traversal if other topmost windows are being rearranged.
        for (int i=0; w && i<128; ++i, w=GetWindow(w,GW_HWNDPREV)) {
            if (w==bar) { behind=true; break; }
        }
    }
    if (!showing || moved || behind)
        SetWindowPos(strip,HWND_TOPMOST,r.left,r.top,r.right-r.left,r.bottom-r.top,
                     SWP_SHOWWINDOW|SWP_NOACTIVATE|SWP_NOOWNERZORDER);
    previous=r;
}

void CALLBACK foregroundChanged(HWINEVENTHOOK,DWORD,HWND,LONG,LONG,DWORD,DWORD) {
    if (strip && enabled) PostMessageW(strip,CheckNow,0,0);
}

LRESULT CALLBACK stripProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case CheckNow:
        layout();
        if (enabled) SetTimer(hwnd,SettleTimer,450,nullptr);
        return 0;
    case WM_TIMER:
        if (w==SettleTimer) KillTimer(hwnd,SettleTimer);
        layout();
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        dirty=true;
        PostMessageW(hwnd,CheckNow,0,0);
        return 0;
    case WM_CLOSE: setStripEnabled(false); return 0;
    }
    return DefWindowProcW(hwnd,message,w,l);
}
} // namespace

bool createStrip() {
    WNDCLASSW wc{};
    wc.hInstance=GetModuleHandleW(nullptr);
    wc.lpszClassName=StripClass;
    wc.lpfnWndProc=stripProc;
    if (!RegisterClassW(&wc)) return false;
    // Do not parent to Explorer. The strip belongs to this process only.
    constexpr DWORD styles=WS_EX_LAYERED|WS_EX_TRANSPARENT|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TOPMOST;
    strip=CreateWindowExW(styles,StripClass,L"",WS_POPUP,0,0,0,0,nullptr,nullptr,wc.hInstance,nullptr);
    return strip!=nullptr;
}

void setStripEnabled(bool on) {
    if (!strip || enabled==on) return;
    enabled=on;
    if (on) {
        // Only foreground changes. No input hooks, no code in other processes.
        foregroundEvent=SetWinEventHook(EVENT_SYSTEM_FOREGROUND,EVENT_SYSTEM_FOREGROUND,
                                        nullptr,foregroundChanged,0,0,WINEVENT_OUTOFCONTEXT);
        SetCoalescableTimer(strip,LayoutTimer,3000,nullptr,500);
        dirty=true;
        layout();
    } else {
        KillTimer(strip,LayoutTimer);
        KillTimer(strip,SettleTimer);
        if (foregroundEvent) UnhookWinEvent(foregroundEvent);
        foregroundEvent=nullptr;
        conceal();
    }
}

bool stripEnabled() { return enabled; }

void updateStrip(const Snapshot& state, bool redraw) {
    const auto changed=[](Reading a,Reading b){return a.state!=b.state || a.level!=b.level;};
    dirty=dirty || redraw || changed(values.headset.now,state.headset.now) ||
          changed(values.displayedMouse().now,state.displayedMouse().now);
    values=state;
    if (enabled && dirty) layout();
}

void destroyStrip() {
    setStripEnabled(false);
    if (strip) DestroyWindow(strip);
    strip=nullptr;
}
} // namespace energy
