#pragma once
#include "reading.h"
#include <windows.h>

namespace energy {
constexpr UINT DataChanged = WM_APP + 1;
constexpr DWORD Interval = 5 * 60 * 1000;
struct Item {
    Reading now;
    ULONGLONG checked = 0;
};
struct Snapshot {
    Item mouse, headset;
    SYSTEMTIME time{};
    bool refreshing = true;

    // Only the display reuses a value. The receiver must still see a down
    // link so it ignores stale voltage packets and rechecks on wake.
    void recordMouse(Reading next, ULONGLONG tick) {
        mouse = {next, tick};
        if (next.valid()) lastMouse = mouse;
        else if (next.state == Status::Missing || next.state == Status::Unverified ||
                 next.state == Status::Charging || next.state == Status::ExternalPower)
            lastMouse = {};
    }
    const Item& displayedMouse() const {
        return mouse.now.state == Status::Disconnected && lastMouse.now.valid()
            ? lastMouse : mouse;
    }

private:
    Item lastMouse;
};

bool startMonitor(HWND window);
void stopMonitor();
void refreshMonitor();
void suspendMonitor(bool suspend);
Snapshot getSnapshot();
bool targetInterface(const wchar_t* path);
// The console diagnostic uses the exact same identification and queries.
Snapshot readOnce();
} // namespace energy
