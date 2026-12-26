#include "panel.h"
#include "taskbar.h"
#include <shellapi.h>
#include <windowsx.h>
#include <commctrl.h>
#include <dbt.h>
#include <hidsdi.h>
#include <dwmapi.h>
#include <wchar.h>
#include <stdio.h>

namespace {
using namespace energy;
constexpr wchar_t ClassName[]=L"Energy.Peripherals.80DA229D.Popup";
constexpr wchar_t Title[]=L"外设电量";
constexpr wchar_t RunKey[]=L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t RunName[]=L"Energy-80DA229D";
constexpr UINT TrayEvent = WM_APP+2, ShowPanel = WM_APP+3;
constexpr UINT QuitApp = WM_APP+4;
enum Timer : UINT_PTR { Scan=1, FinishRefresh, RetryIcon };
enum Command { Open=10, Startup, Exit, ToggleStrip };
HWND window, tips;
HDEVNOTIFY notifications;
Snapshot live;
bool popup=false, inTray=false, refreshing=false, positioned=false;
bool canShowStrip=false;
ULONGLONG autoHiddenAt=0;
int hover=0, focus=0, pressed=0;
HICON trayIcon;
UINT taskbarCreated;
wchar_t registration[32768]{};

void repaint() { if (IsWindowVisible(window)) InvalidateRect(window,nullptr,FALSE); }

bool autoStart() {
    wchar_t value[32768]{};
    DWORD size=sizeof(value);
    return registration[0] &&
           RegGetValueW(HKEY_CURRENT_USER,RunKey,RunName,RRF_RT_REG_SZ,nullptr,value,&size)==ERROR_SUCCESS &&
           !_wcsicmp(value,registration);
}

void toggleStartup() {
    if (!registration[0]) return;
    LSTATUS res;
    if (autoStart()) res=RegDeleteKeyValueW(HKEY_CURRENT_USER,RunKey,RunName);
    else res=RegSetKeyValueW(HKEY_CURRENT_USER,RunKey,RunName,REG_SZ,registration,
                              DWORD((wcslen(registration)+1)*sizeof(wchar_t)));
    if (res!=ERROR_SUCCESS) MessageBoxW(window,L"无法修改当前用户的登录启动项。",Title,MB_OK|MB_ICONWARNING);
}

NOTIFYICONDATAW iconData() {
    NOTIFYICONDATAW n{};
    n.cbSize=sizeof(n);
    n.uID=1;
    n.hWnd=window;
    return n;
}

void updateTray(bool force=false) {
    static wchar_t lastTip[128]{};
    auto n=iconData();
    buildTip(n.szTip,live);
    if (!force && inTray && !wcscmp(lastTip,n.szTip)) return;
    n.uFlags=NIF_ICON|NIF_TIP|NIF_MESSAGE|NIF_SHOWTIP;
    n.uCallbackMessage=TrayEvent;
    n.hIcon=makeIcon(live,GetSystemMetricsForDpi(SM_CXSMICON,GetDpiForSystem()));
    if (!n.hIcon) return;
    bool ok=inTray && Shell_NotifyIconW(NIM_MODIFY,&n);
    if (!ok && Shell_NotifyIconW(NIM_ADD,&n)) {
        n.uVersion=NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION,&n);
        ok=true;
    }
    inTray=ok;
    if (ok) {
        KillTimer(window,RetryIcon);
        lstrcpynW(lastTip,n.szTip,128);
        if (trayIcon) DestroyIcon(trayIcon);
        trayIcon=n.hIcon;
    } else {
        DestroyIcon(n.hIcon);
        SetTimer(window,RetryIcon,10000,nullptr);
    }
}

void setToolRects(bool add) {
    const wchar_t* names[]={nullptr,L"刷新电量 (F5)",L"更多选项"};
    for (int i=Refresh; i<=More; ++i) {
        TOOLINFOW tool{};
        tool.cbSize=sizeof(tool);
        tool.hwnd=window;
        tool.uId=i;
        tool.rect=buttonRect(i,GetDpiForWindow(window));
        tool.lpszText=const_cast<LPWSTR>(names[i]);
        SendMessageW(tips, add ? TTM_ADDTOOLW : TTM_NEWTOOLRECTW,0,(LPARAM)&tool);
    }
}

void requestScan(bool feedback) {
    if (feedback) {
        refreshing=true;
        SetTimer(window,FinishRefresh,550,nullptr);
        repaint();
    }
    refreshMonitor();
}

void showPanel() {
    if (!positioned) {
        NOTIFYICONIDENTIFIER id{};
        id.cbSize=sizeof(id);
        id.hWnd=window;
        id.uID=1;
        RECT icon{};
        if (FAILED(Shell_NotifyIconGetRect(&id,&icon)) || IsRectEmpty(&icon))
            icon={0,0,1,1};
        auto mon=MonitorFromRect(&icon,MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{};
        info.cbSize=sizeof(info);
        GetMonitorInfoW(mon,&info);
        auto work=info.rcWork;
        // Move onto the target monitor first, then take the window's effective DPI.
        SetWindowPos(window,nullptr,work.left,work.top,0,0,SWP_NOZORDER|SWP_NOSIZE|SWP_NOACTIVATE);
        auto dpi=GetDpiForWindow(window);
        int w=px(Width,dpi), h=px(Height,dpi), pad=px(12,dpi);
        int x=work.right-w-pad, y=work.bottom-h-pad;
        if (icon.bottom<=work.top && icon.top!=0) y=work.top+pad;
        if (icon.right<=work.left && icon.left!=0) x=work.left+pad;
        SetWindowPos(window,HWND_TOPMOST,x,y,w,h,SWP_SHOWWINDOW);
        positioned=true;
        hover=focus=pressed=0;
        setToolRects(false);
        repaint();
    } else if (!IsWindowVisible(window)) {
        ShowWindow(window,SW_SHOWNORMAL);
        repaint();
    }
    SetForegroundWindow(window);
    SetFocus(window);
    const auto now=GetTickCount64();
    if (!live.refreshing && (now-live.headset.checked>30000 || now-live.mouse.checked>30000 ||
                              live.mouse.now.state==Status::Disconnected)) requestScan(false);
}

void hidePanel() {
    if (tips) SendMessageW(tips,TTM_POP,0,0);
    ShowWindow(window,SW_HIDE);
    hover=focus=pressed=0;
}

void menu(POINT pt, const RECT* anchor=nullptr);
void action(int id) {
    switch (id) {
    case Refresh: requestScan(true); break;
    case More: {
        RECT r=buttonRect(More,GetDpiForWindow(window));
        MapWindowPoints(window,nullptr,reinterpret_cast<POINT*>(&r),2);
        InflateRect(&r,0,px(3,GetDpiForWindow(window)));
        menu({r.right,r.bottom},&r);
        break;
    }
    case Open: showPanel(); break;
    case ToggleStrip:
        setStripEnabled(!stripEnabled());
        if (stripEnabled()) hidePanel();
        break;
    case Startup: toggleStartup(); break;
    case Exit: DestroyWindow(window); break;
    }
}

void menu(POINT pt, const RECT* anchor) {
    if (popup) return;
    popup=true;
    SendMessageW(tips,TTM_POP,0,0);
    auto handle=CreatePopupMenu();
    if (!IsWindowVisible(window)) AppendMenuW(handle,MF_STRING,Open,L"显示电量");
    AppendMenuW(handle,MF_STRING,Refresh,L"立即刷新");
    if (canShowStrip)
        AppendMenuW(handle,MF_STRING|(stripEnabled()?MF_CHECKED:0),ToggleStrip,L"任务栏电量");
    AppendMenuW(handle,MF_STRING|(autoStart()?MF_CHECKED:0),Startup,L"登录时启动");
    AppendMenuW(handle,MF_SEPARATOR,0,nullptr);
    AppendMenuW(handle,MF_STRING,Exit,L"退出");
    SetForegroundWindow(window);
    TPMPARAMS pos{};
    pos.cbSize=sizeof(pos);
    if (anchor) pos.rcExclude=*anchor;
    int choice=TrackPopupMenuEx(handle,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTALIGN|TPM_RIGHTBUTTON|TPM_VERTICAL,
                                pt.x,pt.y,window,anchor?&pos:nullptr);
    DestroyMenu(handle);
    PostMessageW(window,WM_NULL,0,0);
    popup=false;
    action(choice);
}

int hit(POINT point) {
    UINT dpi=GetDpiForWindow(window);
    for (int id=Refresh;id<=More;id++) {
        auto r=buttonRect(id,dpi);
        if (PtInRect(&r,point)) return id;
    }
    return 0;
}

void theme() {
    BOOL dark=!lightTheme(false);
    const int round=2;
    DwmSetWindowAttribute(window,20,&dark,sizeof(dark));  // DWMWA_USE_IMMERSIVE_DARK_MODE
    DwmSetWindowAttribute(window,33,&round,sizeof(round)); // DWMWA_WINDOW_CORNER_PREFERENCE
    updateTray(true);
    updateStrip(live,true);
    repaint();
}

LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    if (msg==taskbarCreated && taskbarCreated) {
        inTray=false;
        updateTray(true);
        updateStrip(live,true);
        return 0;
    }
    switch(msg) {
    case WM_CREATE: {
        window=hwnd;
        tips=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_NOPREFIX|TTS_ALWAYSTIP,
                            CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,
                            hwnd,nullptr,GetModuleHandleW(nullptr),nullptr);
        setToolRects(true);
        DEV_BROADCAST_DEVICEINTERFACE_W filter{};
        filter.dbcc_size=sizeof(filter);
        filter.dbcc_devicetype=DBT_DEVTYP_DEVICEINTERFACE;
        HidD_GetHidGuid(&filter.dbcc_classguid);
        notifications=RegisterDeviceNotificationW(hwnd,&filter,DEVICE_NOTIFY_WINDOW_HANDLE);
        if (!startMonitor(hwnd)) return -1;
        theme();
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_PAINT:
        paintPanel(hwnd,live,hover,focus,refreshing||live.refreshing);
        return 0;
    case DataChanged:
        live=getSnapshot();
        updateTray();
        updateStrip(live);
        repaint();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(w)==WA_INACTIVE && stripEnabled() && !popup && IsWindowVisible(hwnd)) {
            autoHiddenAt=GetTickCount64();
            hidePanel();
        }
        break;
    case ShowPanel: showPanel(); return 0;
    case QuitApp: DestroyWindow(hwnd); return 0;
    case TrayEvent: {
        switch (LOWORD(l)) {
        case WM_LBUTTONUP:  // legacy shell
            if (HIWORD(l)!=0) break;
            [[fallthrough]];
        case NIN_SELECT:
        case NIN_KEYSELECT:
            if (IsWindowVisible(hwnd)) hidePanel();
            else if (GetTickCount64()-autoHiddenAt>250) showPanel();
            break;
        case WM_RBUTTONUP:
            if (HIWORD(l)!=0) break;
            [[fallthrough]];
        case WM_CONTEXTMENU: {
            POINT p{GET_X_LPARAM(w),GET_Y_LPARAM(w)};
            if (HIWORD(l)==0 || (p.x==-1 && p.y==-1)) GetCursorPos(&p);
            menu(p);
            break;
        }}
        return 0;
    }
    case WM_MOUSEMOVE: {
        int next=hit({GET_X_LPARAM(l),GET_Y_LPARAM(l)});
        if (next!=hover) {
            hover=next;
            focus=0;
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,hwnd,0};
            TrackMouseEvent(&track);
            repaint();
        }
        return 0;
    }
    case WM_MOUSELEAVE: hover=0; repaint(); return 0;
    case WM_SETCURSOR:
        if (LOWORD(l)==HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd,&pt);
            SetCursor(LoadCursorW(nullptr,hit(pt)?IDC_HAND:IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        pressed=hit(pt);
        if (pressed) SetCapture(hwnd);
        else {
            ClientToScreen(hwnd,&pt);
            SendMessageW(hwnd,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(pt.x,pt.y));
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        int id=pressed;
        pressed=0;
        if (GetCapture()==hwnd) ReleaseCapture();
        if (id && id==hit({GET_X_LPARAM(l),GET_Y_LPARAM(l)})) action(id);
        return 0;
    }
    case WM_CAPTURECHANGED: pressed=0; return 0;
    case WM_CONTEXTMENU: {
        POINT pt{GET_X_LPARAM(l),GET_Y_LPARAM(l)};
        if (pt.x==-1 && pt.y==-1) action(More); else menu(pt);
        return 0;
    }
    case WM_KEYDOWN:
        if (w==VK_ESCAPE) hidePanel();
        else if (w==VK_F5) action(Refresh);
        else if (w==VK_TAB) {
            hover=0;
            if (!focus) focus=GetKeyState(VK_SHIFT)<0 ? More : Refresh;
            else focus=focus==Refresh ? More : Refresh;
            repaint();
        } else if (w==VK_RETURN || w==VK_SPACE) action(focus?focus:Refresh);
        return 0;
    case WM_DPICHANGED: {
        auto r=reinterpret_cast<RECT*>(l);
        SetWindowPos(hwnd,nullptr,r->left,r->top,px(Width,HIWORD(w)),px(Height,HIWORD(w)),
                     SWP_NOACTIVATE|SWP_NOZORDER);
        setToolRects(false);
        repaint();
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        if (window) theme();
        break;
    case WM_DISPLAYCHANGE:
        positioned=false;
        if (IsWindowVisible(hwnd)) { hidePanel(); showPanel(); }
        updateTray(true);
        break;
    case WM_DEVICECHANGE:
        if ((w==DBT_DEVICEARRIVAL || w==DBT_DEVICEREMOVECOMPLETE) && l) {
            auto b=reinterpret_cast<DEV_BROADCAST_DEVICEINTERFACE_W*>(l);
            if (b->dbcc_devicetype==DBT_DEVTYP_DEVICEINTERFACE && targetInterface(b->dbcc_name))
                SetTimer(hwnd,Scan,450,nullptr);
        }
        return TRUE;
    case WM_POWERBROADCAST:
        if (w==PBT_APMSUSPEND) suspendMonitor(true);
        else if (w==PBT_APMRESUMEAUTOMATIC || w==PBT_APMRESUMESUSPEND) {
            suspendMonitor(false);
            SetTimer(hwnd,Scan,2000,nullptr);
        }
        return TRUE;
    case WM_TIMER:
        KillTimer(hwnd,w);
        if (w==Scan) refreshMonitor();
        if (w==FinishRefresh) { refreshing=false; repaint(); }
        if (w==RetryIcon) updateTray(true);
        return 0;
    case WM_CLOSE: hidePanel(); return 0;
    case WM_ENDSESSION: if (w) DestroyWindow(hwnd); return 0;
    case WM_DESTROY: {
        destroyStrip();
        if (notifications) UnregisterDeviceNotification(notifications);
        auto icon=iconData();
        Shell_NotifyIconW(NIM_DELETE,&icon);
        if (trayIcon) DestroyIcon(trayIcon);
        stopMonitor();
        PostQuitMessage(0);
        return 0;
    }}
    return DefWindowProcW(hwnd,msg,w,l);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,LPWSTR arguments,int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const bool background=!_wcsicmp(arguments,L"--background");
    const bool quit=!_wcsicmp(arguments,L"--exit");
    HANDLE single=CreateMutexW(nullptr,FALSE,L"Local\\Energy.Peripherals.80DA229D");
    if (!single) return 1;
    if (GetLastError()==ERROR_ALREADY_EXISTS) {
        if (!background) {
            HWND other=FindWindowW(ClassName,Title);
            if (other) {
                DWORD pid=0;
                GetWindowThreadProcessId(other,&pid);
                AllowSetForegroundWindow(pid);
                PostMessageW(other,quit?QuitApp:ShowPanel,0,0);
            }
        }
        CloseHandle(single);
        return 0;
    }
    if (quit) { CloseHandle(single); return 0; }
    wchar_t path[32768]{};
    DWORD len=GetModuleFileNameW(nullptr,path,32768);
    if (len && len<32740) swprintf(registration,32768,L"\"%ls\" --background",path);
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    taskbarCreated=RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc{};
    wc.hInstance=instance;
    wc.lpszClassName=ClassName;
    wc.lpfnWndProc=procedure;
    wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(101));
    wc.style=CS_DROPSHADOW|CS_HREDRAW|CS_VREDRAW;
    if (!RegisterClassW(&wc)) return 1;
    // --panel also exposes the window on the taskbar.
    DWORD style=!_wcsicmp(arguments,L"--panel")?WS_EX_APPWINDOW:WS_EX_TOOLWINDOW;
    if (!CreateWindowExW(style|WS_EX_TOPMOST,ClassName,Title,WS_POPUP,0,0,
                         energy::Width,energy::Height,nullptr,nullptr,instance,nullptr)) {
        MessageBoxW(nullptr,L"无法创建外设电量窗口。",Title,MB_OK|MB_ICONERROR);
        return 1;
    }
    canShowStrip=createStrip();
    const bool panelMode=style==WS_EX_APPWINDOW;
    if (canShowStrip && !panelMode) setStripEnabled(true);
    if (panelMode || !inTray || (!canShowStrip && !background)) showPanel();
    MSG message{};
    while (GetMessageW(&message,nullptr,0,0)>0) {
        if (message.hwnd==window && message.message>=WM_MOUSEFIRST && message.message<=WM_MOUSELAST)
            SendMessageW(tips,TTM_RELAYEVENT,0,(LPARAM)&message);
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    CloseHandle(single);
    return 0;
}
