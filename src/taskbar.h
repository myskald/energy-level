#pragma once
#include "monitor.h"

namespace energy {
constexpr int StripWidth=140, StripHeight=28;

// Physical coordinates, exclusive right and bottom edges. Windows 11's
// legacy ReBar can end before the final XAML button. For the centered
// layout take the wider bound, including the reflection of the Start edge.
inline bool fitStrip(RECT bar, RECT start, RECT buttons, RECT tray, UINT dpi, RECT& out) {
    if (dpi<72 || dpi>768) return false;
    int w=MulDiv(StripWidth,dpi,96), h=MulDiv(StripHeight,dpi,96);
    int gap=MulDiv(16,dpi,96);
    if (bar.bottom-bar.top<h || bar.bottom-bar.top>MulDiv(96,dpi,96) ||
        start.left<=bar.left || start.right<=start.left || buttons.right<=buttons.left ||
        tray.left<=start.right || tray.right>bar.right+2 || tray.right<=tray.left ||
        start.top>=bar.bottom || start.bottom<=bar.top ||
        tray.top>=bar.bottom || tray.bottom<=bar.top) return false;
    int end=bar.right-(start.left-bar.left)+2;
    if (buttons.right>end) end=buttons.right;
    int x=tray.left-gap-w;
    if (x<end+gap) {
        // Reserve the left edge for Widgets. No room on either side: tray only.
        x=start.left-gap-w;
        if (x<bar.left+MulDiv(200,dpi,96)) return false;
    }
    int y=bar.top+(bar.bottom-bar.top-h)/2;
    out={x,y,x+w,y+h};
    return true;
}

bool createStrip();
void updateStrip(const Snapshot& state, bool redraw=false);
void setStripEnabled(bool enabled);
bool stripEnabled();
void destroyStrip();

// Premultiplied ARGB, also used by the layout verification utility.
HBITMAP drawStrip(const Snapshot& s, UINT dpi, bool light);
} // namespace energy
