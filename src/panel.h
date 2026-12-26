#pragma once
#include "monitor.h"

namespace energy {
enum Control { Refresh = 1, More };
constexpr int Width = 336, Height = 170;
inline int px(int n, UINT dpi) { return MulDiv(n, (int)dpi, 96); }
RECT buttonRect(int id, UINT dpi);
bool lightTheme(bool system);
void drawPanel(HDC dc, int width, int height, UINT dpi, bool lightMode,
               const Snapshot& snapshot, int hover, int focus, bool updating);
void paintPanel(HWND window, const Snapshot& snapshot, int hover, int focus, bool updating);
HICON makeIcon(const Snapshot& data, int size);
void buildTip(wchar_t (&tip)[128], const Snapshot& data);
} // namespace energy
