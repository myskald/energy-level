#include "monitor.h"
#include <cfgmgr32.h>
#include <hidsdi.h>
#include <wchar.h>

namespace energy {
namespace {
struct Model {
    const wchar_t *pathId, *product;
    USHORT vendor, pid, revision, page;
};
constexpr Model Ulx{L"#vid_361d&pid_0100&", L"UltralightX dongle", 0x361D,0x0100,0x0303,0xFF00};
constexpr Model G9{L"#vid_291d&pid_385d&", L"MCHOSE G9 Pro", 0x291D,0x385D,0x0007,0xFF90};
HANDLE stopEvent, kickEvent, worker;
HWND recipient;
SRWLOCK guard = SRWLOCK_INIT;
volatile LONG paused = 0;
Snapshot shared;

struct Handle {
    HANDLE h = nullptr;
    Handle() = default;
    explicit Handle(HANDLE value) : h(value) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    explicit operator bool() const { return h && h != INVALID_HANDLE_VALUE; }
    void reset(HANDLE value = nullptr) {
        if (*this) CloseHandle(h);
        h = value;
    }
};

bool matchesPath(const wchar_t* path, const Model& m) {
    // HID interfaces use \\?\hid#vid_xxxx&pid_xxxx&... . Ignore unrelated collections.
    const wchar_t* id = wcschr(path, L'#');
    return id && !_wcsnicmp(id, m.pathId, wcslen(m.pathId));
}

bool matchesCaps(HANDLE h, const Model& m) {
    HIDD_ATTRIBUTES attr{};
    attr.Size = sizeof(attr);
    if (!HidD_GetAttributes(h, &attr) || attr.VendorID != m.vendor ||
        attr.ProductID != m.pid || attr.VersionNumber != m.revision) return false;

    PHIDP_PREPARSED_DATA data = nullptr;
    if (!HidD_GetPreparsedData(h, &data)) return false;
    HIDP_CAPS caps{};
    NTSTATUS res = HidP_GetCaps(data, &caps);
    HidD_FreePreparsedData(data);
    if (res != HIDP_STATUS_SUCCESS || caps.UsagePage != m.page || caps.Usage != 1 ||
        caps.InputReportByteLength != 64 || caps.OutputReportByteLength != 64 ||
        caps.FeatureReportByteLength != 0) return false;

    wchar_t name[128]{};
    return HidD_GetProductString(h, name, sizeof(name)) && !wcscmp(name, m.product);
}

HANDLE openPath(const wchar_t* path, DWORD access) {
    return CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                       OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
}

// Enumerate with zero requested access. Only a unique, verified vendor
// collection is re-opened for status traffic, then its identity is checked again.
Status connect(const Model& m, Handle& device) {
    device.reset();
    GUID id{};
    HidD_GetHidGuid(&id);
    ULONG size = 0;
    if (CM_Get_Device_Interface_List_SizeW(&size, &id, nullptr, 0) != CR_SUCCESS ||
        size < 1 || size > 1024*1024) return Status::Busy;
    auto paths = static_cast<wchar_t*>(HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                 (size+2) * sizeof(wchar_t)));
    if (!paths) return Status::Busy;
    Status state = Status::Missing;
    const wchar_t* found = nullptr;
    if (CM_Get_Device_Interface_ListW(&id, nullptr, paths, size, 0) != CR_SUCCESS) {
        state = Status::Busy;
    } else {
        for (auto p = paths; *p; p += wcslen(p)+1) {
            if (!matchesPath(p, m)) continue;
            Handle info(openPath(p, 0));
            if (!info) { state = Status::Busy; continue; }
            if (state == Status::Missing) state = Status::Unverified;
            if (!matchesCaps(info.h, m)) continue;
            if (found) {
                found = nullptr;
                state = Status::Unverified;
                break;
            }
            found = p;
        }
        if (found) {
            device.reset(openPath(found, GENERIC_READ | GENERIC_WRITE));
            if (!device) state = Status::Busy;
            else if (!matchesCaps(device.h, m)) {
                device.reset();
                state = Status::Unverified;
            } else state = Status::Pending;
        }
    }
    HeapFree(GetProcessHeap(), 0, paths);
    return state;
}

bool stopping() {
    return InterlockedCompareExchange(&paused, 0, 0) ||
           (stopEvent && WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0);
}

// Own the OVERLAPPED and buffer through completion, including cancellation.
class Transfer {
    Handle done{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    OVERLAPPED ov{};
    HANDLE device = nullptr;
    bool pending = false;
    DWORD count = 0;
public:
    Packet bytes{};
    ~Transfer() { abort(); }
    void abort() {
        if (!pending) return;
        CancelIoEx(device, &ov);
        GetOverlappedResult(device, &ov, &count, TRUE);
        pending = false;
    }
    HANDLE event() const { return done.h; }
    bool begin(HANDLE h, bool output = false) {
        if (!done || pending || stopping()) return false;
        ResetEvent(done.h);
        device = h;
        ov = {};
        ov.hEvent = done.h;
        count = 0;
        BOOL ok = output ? WriteFile(h, bytes, sizeof(bytes), &count, &ov)
                         : ReadFile(h, bytes, sizeof(bytes), &count, &ov);
        if (ok) SetEvent(done.h);
        else if (GetLastError() == ERROR_IO_PENDING) pending = true;
        else return false;
        return true;
    }
    bool finish(DWORD timeout) {
        if (pending) {
            HANDLE events[]{done.h, stopEvent};
            if (WaitForMultipleObjects(stopEvent ? 2 : 1, events, FALSE, timeout) != WAIT_OBJECT_0) {
                abort();
                return false;
            }
            pending = false;
            if (!GetOverlappedResult(device, &ov, &count, FALSE)) return false;
        }
        return count == sizeof(bytes);
    }
};

int getMouseField(HANDLE device, uint8_t field, bool& disconnected) {
    Transfer io;
    io.bytes[0] = 4;
    io.bytes[1] = 2;
    io.bytes[2] = 0x80 | field;
    if (!io.begin(device, true) || !io.finish(500)) return -1;
    const auto until = GetTickCount64()+650;
    for (;;) {
        const auto now = GetTickCount64();
        if (now >= until || !io.begin(device) || !io.finish(DWORD(until-now))) return -1;
        if (mouseField(io.bytes, Link) == 0) {
            disconnected = true;
            return -1;
        }
        int v = mouseField(io.bytes, field);
        if (v >= 0) return v;
    }
}

Reading sampleMouse(Handle& device) {
    const auto state = connect(Ulx, device);
    if (!device) return {state};
    bool down = false;
    int link = getMouseField(device.h, Link, down);
    if (down) return {Status::Disconnected};
    if (link != 1) return {link < 0 ? Status::NoReply : Status::Unknown};
    int mv = getMouseField(device.h, Voltage, down);
    if (down) return {Status::Disconnected};
    if (mv < 0) return {Status::NoReply};
    int charging = getMouseField(device.h, Charge, down);
    if (down) return {Status::Disconnected};
    if (charging < 0) return {Status::NoReply};
    return mouseReading(link, mv, charging);
}

Reading sampleHeadset() {
    Handle headset;
    const auto state = connect(G9, headset);
    if (!headset) return {state};
    Transfer io;
    io.bytes[0] = 0x55;
    io.bytes[1] = 0x65;
    io.bytes[2] = 1;
    if (!io.begin(headset.h, true) || !io.finish(500)) return {Status::NoReply};
    const auto until = GetTickCount64()+1000;
    for (;;) {
        const auto now = GetTickCount64();
        if (now >= until || !io.begin(headset.h) || !io.finish(DWORD(until-now)))
            return {Status::NoReply};
        if (io.bytes[0] == 0x55 && (io.bytes[1] == 0x65 || io.bytes[1] == 0x0a))
            return headsetReading(io.bytes);
    }
}

void publish(const Snapshot& snapshot) {
    AcquireSRWLockExclusive(&guard);
    shared = snapshot;
    ReleaseSRWLockExclusive(&guard);
    PostMessageW(recipient, DataChanged, 0, 0);
}

DWORD WINAPI monitorLoop(void*) {
    Handle mouse;
    Transfer watch;
    Snapshot data;
    bool watching = false;
    bool full = true, mouseOnly = false;
    ULONGLONG next = 0;
    HANDLE signals[]{stopEvent, kickEvent, watch.event()};
    for (;;) {
        if (WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0) break;
        if (stopping()) {
            watch.abort();
            mouse.reset();
            watching = false;
            full = true;
            if (WaitForMultipleObjects(2, signals, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) break;
            continue;
        }
        if (full || mouseOnly) {
            watch.abort();
            watching = false;
            data.refreshing = true;
            publish(data);
            const Reading reading = sampleMouse(mouse);
            data.recordMouse(reading, GetTickCount64());
            // Start listening before the headset request, to catch a concurrent
            // sleep/wake even when the headset times out.
            if (mouse) watching = watch.begin(mouse.h);
            if (full && !stopping()) {
                data.headset = {sampleHeadset(), GetTickCount64()};
                next = GetTickCount64()+Interval;
            }
            data.refreshing = false;
            GetLocalTime(&data.time);
            if (!stopping()) publish(data);
            full = mouseOnly = false;
        }
        const auto now = GetTickCount64();
        DWORD timeout = next > now ? DWORD(next-now) : 0;
        DWORD r = WaitForMultipleObjects(watching ? 3 : 2, signals, FALSE, timeout);
        if (r == WAIT_OBJECT_0 || r == WAIT_FAILED) break;
        if (r == WAIT_OBJECT_0+1 || r == WAIT_TIMEOUT) {
            full = true;
            continue;
        }
        // Only the FF00 status collection is open. No raw pointer input.
        watching = false;
        if (!watch.finish(0)) {
            mouse.reset();
            data.recordMouse({Status::NoReply}, GetTickCount64());
            publish(data);
            continue;
        }
        const auto old = data.mouse.now;
        const int link = mouseField(watch.bytes, Link);
        const int charge = mouseField(watch.bytes, Charge);
        const int mv = mouseField(watch.bytes, Voltage);
        Reading value = old;
        if (link == 0) value = {Status::Disconnected};
        else if (link == 1 && !old.valid() && old.state != Status::Charging) mouseOnly = true;
        else if (charge == 1 && old.valid()) value = {Status::Charging};
        else if (charge == 0 && old.state == Status::Charging) mouseOnly = true;
        else if (mv >= 0 && old.valid()) value = mouseReading(1, mv, 0);
        if (value.state != old.state || value.level != old.level) {
            data.recordMouse(value, GetTickCount64());
            GetLocalTime(&data.time);
            publish(data);
        }
        if (!mouseOnly && mouse) watching = watch.begin(mouse.h);
        if (GetTickCount64() >= next) full = true;
    }
    return 0;
}
} // namespace

bool targetInterface(const wchar_t* path) {
    return path && (matchesPath(path, Ulx) || matchesPath(path, G9));
}

Snapshot readOnce() {
    Snapshot data;
    Handle h;
    const Reading reading = sampleMouse(h);
    data.recordMouse(reading, GetTickCount64());
    data.headset = {sampleHeadset(), GetTickCount64()};
    GetLocalTime(&data.time);
    data.refreshing = false;
    return data;
}

bool startMonitor(HWND window) {
    recipient = window;
    stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    kickEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (stopEvent && kickEvent) worker = CreateThread(nullptr, 0, monitorLoop, nullptr, 0, nullptr);
    if (!worker) { stopMonitor(); return false; }
    return true;
}
void refreshMonitor() { if (kickEvent) SetEvent(kickEvent); }
void suspendMonitor(bool suspend) {
    InterlockedExchange(&paused, suspend ? 1 : 0);
    refreshMonitor();
}
void stopMonitor() {
    if (worker) {
        SetEvent(stopEvent);
        WaitForSingleObject(worker, INFINITE);
        CloseHandle(worker);
    }
    if (stopEvent) CloseHandle(stopEvent);
    if (kickEvent) CloseHandle(kickEvent);
    worker = stopEvent = kickEvent = nullptr;
}
Snapshot getSnapshot() {
    AcquireSRWLockShared(&guard);
    Snapshot copy = shared;
    ReleaseSRWLockShared(&guard);
    return copy;
}
} // namespace energy
