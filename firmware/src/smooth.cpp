#include "smooth.h"

static int stepOf(int32_t v) {             // ~1/6 of the remainder every ms, at least 1, at most 127
    int32_t a = v < 0 ? -v : v;
    int32_t st = (a + 5) / 6;
    if (st < 1) st = 1;
    if (st > 127) st = 127;
    if (st > a) st = a;
    return (int)(v < 0 ? -st : st);
}

void smRel(KvmHid &h, KvmSmooth &s, uint8_t buttons, int dx, int dy, int wheel) {
    if (buttons != s.rbtn) {
        // deliver all pending motion first, then the button change
        kvmRelMouse(h, s.rbtn, s.rdx, s.rdy, s.rw);
        s.rdx = s.rdy = s.rw = 0;
        s.rbtn = buttons;
        kvmRelMouse(h, buttons, 0, 0, 0);
    }
    s.rdx += dx;
    s.rdy += dy;
    s.rw += wheel;
}

void smAbs(KvmHid &h, KvmSmooth &s, uint8_t buttons, uint16_t x, uint16_t y, int wheel) {
    s.tx = x;
    s.ty = y;
    if (!s.absHave || buttons != s.abtn || wheel) {
        // first point, click or wheel: straight to the exact position
        s.cx = s.tx;
        s.cy = s.ty;
        s.absHave = true;
        s.abtn = buttons;
        kvmAbsMouse(h, buttons, (uint16_t)s.cx, (uint16_t)s.cy, wheel);
    }
}

void smTick(KvmHid &h, KvmSmooth &s) {
    if (s.rdx || s.rdy || s.rw) {
        int sx = s.rdx ? stepOf(s.rdx) : 0, sy = s.rdy ? stepOf(s.rdy) : 0;
        int sw = s.rw > 127 ? 127 : (s.rw < -127 ? -127 : (int)s.rw);
        kvmRelMouse(h, s.rbtn, sx, sy, sw);
        s.rdx -= sx;
        s.rdy -= sy;
        s.rw -= sw;
    }
    if (s.absHave && (s.cx != s.tx || s.cy != s.ty)) {
        int32_t ddx = s.tx - s.cx, ddy = s.ty - s.cy;
        // a quarter of the distance every ms (arrives in ~15 ms), exact final steps
        s.cx += (ddx > -8 && ddx < 8) ? ddx : ddx / 4;
        s.cy += (ddy > -8 && ddy < 8) ? ddy : ddy / 4;
        kvmAbsMouse(h, s.abtn, (uint16_t)s.cx, (uint16_t)s.cy, 0);
    }
}

void smReset(KvmSmooth &s) { s = KvmSmooth(); }
