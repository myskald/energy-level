#pragma once
#include <stdint.h>

namespace energy {
enum class Device { Mouse, Headset };
enum class Status {
    Pending, Battery, Charging, ExternalPower, Disconnected,
    Missing, Unverified, Unknown, Busy, NoReply
};

struct Reading {
    Status state = Status::Pending;
    int level = -1;
    int mv = 0;
    bool valid() const { return state == Status::Battery && level >= 0 && level <= 100; }
};

// XPanel ULX calibration, expressed in millivolts and tenths of one percent.
inline int estimate(int mv) {
    constexpr int x[] = {3000, 3620, 3660, 3740, 3880, 4170, 4380};
    constexpr int y[] = {2, 50, 100, 250, 500, 750, 1000};
    // 4380 is the 100% point, not the largest valid sample. This receiver
    // reports 4388 mV after a full charge. Keep a separate bad-packet guard.
    if (mv < x[0] || mv > 4500) return -1;
    if (mv >= x[6]) return 100;
    for (int i = 1; i < 7; ++i) {
        if (mv < x[i-1] || mv > x[i]) continue;
        const int span = x[i] - x[i-1];
        const int total = y[i-1] * (x[i]-mv) + y[i] * (mv-x[i-1]);
        return (total + span*5) / (span*10);
    }
    return -1;
}

using Packet = uint8_t[64];
constexpr uint8_t Link = 0x24, Voltage = 0x05, Charge = 0x25;

inline int mouseField(const Packet& b, uint8_t field) {
    const int size = field == Voltage ? 2 : 1;
    if (b[0] != 5 || b[1] != 2 + size || b[2] != field || b[3] != size) return -1;
    return size == 2 ? (b[4] | (b[5] << 8)) : b[4];
}

inline Reading mouseReading(int link, int mv, int charge) {
    if (link == 0) return {Status::Disconnected};
    if (link != 1) return {Status::Unknown};
    if (charge == 1) return {Status::Charging};
    const int pct = estimate(mv);
    if (charge != 0 || pct < 0) return {Status::Unknown};
    return {Status::Battery, pct, mv};
}

inline Reading headsetReading(const Packet& b) {
    if (b[0] != 0x55) return {Status::Unknown};
    if (b[1] == 0x0a) return {Status::Disconnected};
    if (b[1] != 0x65) return {Status::Unknown};
    if (b[3] == 0x1a) return {Status::Disconnected};
    if (b[3] == 2 && b[2] > 0 && b[2] <= 100) return {Status::Battery, b[2]};
    // G9 Pro may freeze its previous percentage on USB power. 00 and 04
    // are ambiguous between firmware revisions, so do not infer "full".
    if (b[3] == 3) return {Status::ExternalPower};
    return {Status::Unknown};
}

inline int lowest(Reading mouse, Reading headset) {
    if (!mouse.valid()) return headset.valid() ? headset.level : -1;
    if (!headset.valid()) return mouse.level;
    return mouse.level < headset.level ? mouse.level : headset.level;
}
} // namespace energy
