#include "kvmproto.h"
#include "keymap.h"
#include <string.h>

enum : uint8_t {
    MAGIC = 0x33, MAGIC_RESP = 0x34,
    RESP_NONE = 0x24, RESP_CRC = 0x40, RESP_INVALID = 0x45, RESP_TIMEOUT = 0x48,
    PONG_OK = 0x80, PONG_CAPS = 0x01, PONG_SCROLL = 0x02, PONG_NUM = 0x04,
    PONG_KBD_OFF = 0x08, PONG_MOUSE_OFF = 0x10,
    OUT1_DYNAMIC = 0x80, OUT1_KBD_USB = 0x01, OUT1_MOUSE_MASK = 0x38, OUT2_HAS_USB = 0x01,
};

uint16_t kvmCrc16(const uint8_t *buf, int len) {
    uint16_t crc = 0xFFFF;
    for (int i = 0; i < len; i++) {
        crc ^= buf[i];
        for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
    }
    return crc;
}

static void kbdReport(KvmHid &h) {
    uint8_t r[8] = {h.mods, 0};
    memcpy(r + 2, h.keys, 6);
    if (h.sendKbd) h.sendKbd(r);
}

static void mouseReport(KvmHid &h, int8_t wheel = 0, int8_t dx = 0, int8_t dy = 0) {
    if (h.mouseMode == KVM_MOUSE_REL) {
        uint8_t r[4] = {h.buttons, (uint8_t)dx, (uint8_t)dy, (uint8_t)wheel};
        if (h.sendRel) h.sendRel(r);
    } else {
        uint16_t x = (uint16_t)(((int32_t)h.absX + 32768) / 2);
        uint16_t y = (uint16_t)(((int32_t)h.absY + 32768) / 2);
        uint8_t r[6] = {h.buttons, (uint8_t)x, (uint8_t)(x >> 8), (uint8_t)y, (uint8_t)(y >> 8), (uint8_t)wheel};
        if (h.sendAbs) h.sendAbs(r);
    }
}

static void key(KvmHid &h, uint8_t code, bool down) {
    if (KVM_MODS[code]) {
        if (down) h.mods |= KVM_MODS[code];
        else h.mods &= ~KVM_MODS[code];
    } else if (KVM_KEYS[code]) {
        uint8_t k = KVM_KEYS[code];
        if (down) {
            int pos = -1;
            for (int i = 0; i < 6; i++) {
                if (h.keys[i] == k) return;
                if (h.keys[i] == 0 && pos < 0) pos = i;
            }
            h.keys[pos >= 0 ? pos : 0] = k;
        } else {
            for (int i = 0; i < 6; i++) if (h.keys[i] == k) h.keys[i] = 0;
        }
    } else {
        return;
    }
    kbdReport(h);
}

static void button(KvmHid &h, uint8_t a, uint8_t b) {
    auto upd = [&](uint8_t sel, uint8_t st, uint8_t bit, uint8_t byte) {
        if (byte & sel) {
            if (byte & st) h.buttons |= bit;
            else h.buttons &= ~bit;
        }
    };
    upd(0x80, 0x08, 0x01, a);  // left
    upd(0x40, 0x04, 0x02, a);  // right
    upd(0x20, 0x02, 0x04, a);  // middle
    upd(0x80, 0x08, 0x08, b);  // back
    upd(0x40, 0x04, 0x10, b);  // forward
    mouseReport(h);
}

uint8_t kvmHandle(KvmHid &h, const uint8_t d[8]) {
    if (d[0] != MAGIC || kvmCrc16(d, 6) != (uint16_t)((d[6] << 8) | d[7])) return RESP_CRC;
    const uint8_t *a = d + 2;
    switch (d[1]) {
        case 0x01: case 0x05: return PONG_OK;       // ping, set_connected
        case 0x02: return 0;                        // repeat
        case 0x03: return PONG_OK;                  // set_kbd: USB only
        case 0x04: {                                // set_mouse
            uint8_t m = a[0] & OUT1_MOUSE_MASK;
            if (m == KVM_MOUSE_ABS || m == KVM_MOUSE_REL) h.mouseMode = m;
            return PONG_OK;
        }
        case 0x10:                                  // clear
            h.mods = 0;
            memset(h.keys, 0, 6);
            h.buttons = 0;
            kbdReport(h);
            mouseReport(h);
            return PONG_OK;
        case 0x11: key(h, a[0], a[1] != 0); return PONG_OK;
        case 0x13: button(h, a[0], a[1]); return PONG_OK;
        case 0x12:                                  // absolute mouse
            if (h.mouseMode == KVM_MOUSE_ABS) {
                h.absX = (int16_t)((a[0] << 8) | a[1]);
                h.absY = (int16_t)((a[2] << 8) | a[3]);
                mouseReport(h);
            }
            return PONG_OK;
        case 0x15:                                  // relative mouse
            if (h.mouseMode == KVM_MOUSE_REL) mouseReport(h, 0, (int8_t)a[0], (int8_t)a[1]);
            return PONG_OK;
        case 0x14: mouseReport(h, (int8_t)a[1]); return PONG_OK;  // wheel (vertical only)
    }
    return RESP_INVALID;
}

void kvmBuildResponse(const KvmHid &h, uint8_t code, uint8_t out[8]) {
    memset(out, 0, 8);
    out[0] = MAGIC_RESP;
    if (code & PONG_OK) {
        uint8_t r = PONG_OK;
        if (h.leds & 0x01) r |= PONG_NUM;
        if (h.leds & 0x02) r |= PONG_CAPS;
        if (h.leds & 0x04) r |= PONG_SCROLL;
        if (!h.usbOnline) r |= PONG_KBD_OFF | PONG_MOUSE_OFF;
        out[1] = r;
        out[2] = OUT1_DYNAMIC | OUT1_KBD_USB | h.mouseMode;
        out[3] = OUT2_HAS_USB;
    } else {
        out[1] = code;
    }
    uint16_t c = kvmCrc16(out, 6);
    out[6] = c >> 8;
    out[7] = c & 0xFF;
}

bool kvmFeed(KvmHid &h, KvmFramer &f, uint8_t b, uint32_t nowMs, uint8_t resp[8]) {
    f.buf[f.idx++] = b;
    f.lastMs = nowMs;
    if (f.idx < 8) return false;
    f.idx = 0;
    uint8_t code = kvmHandle(h, f.buf);
    if (code == 0) code = f.prevCode;
    else f.prevCode = code;
    if (code & PONG_OK) h.okCount++;
    else h.errCount++;
    kvmBuildResponse(h, code, resp);
    return true;
}

bool kvmTimeout(KvmHid &h, KvmFramer &f, uint32_t nowMs, uint8_t resp[8]) {
    if (f.idx == 0 || nowMs - f.lastMs <= 100) return false;
    f.idx = 0;
    f.prevCode = RESP_TIMEOUT;
    h.errCount++;
    kvmBuildResponse(h, RESP_TIMEOUT, resp);
    return true;
}

void kvmKey(KvmHid &h, uint8_t mcu, bool down) { key(h, mcu, down); }

static int clampStep(int v) { return v > 127 ? 127 : (v < -127 ? -127 : v); }

void kvmRelMouse(KvmHid &h, uint8_t buttons, int dx, int dy, int wheel) {
    if (!h.sendRel) return;
    buttons &= 0x1F;
    do {
        int sx = clampStep(dx), sy = clampStep(dy), sw = clampStep(wheel);
        uint8_t r[4] = {buttons, (uint8_t)(int8_t)sx, (uint8_t)(int8_t)sy, (uint8_t)(int8_t)sw};
        h.sendRel(r);
        dx -= sx; dy -= sy; wheel -= sw;
    } while (dx || dy || wheel);
}

void kvmAbsMouse(KvmHid &h, uint8_t buttons, uint16_t x, uint16_t y, int wheel) {
    if (!h.sendAbs) return;
    if (x > 32767) x = 32767;
    if (y > 32767) y = 32767;
    uint8_t r[6] = {(uint8_t)(buttons & 0x1F), (uint8_t)x, (uint8_t)(x >> 8), (uint8_t)y, (uint8_t)(y >> 8),
                    (uint8_t)(int8_t)clampStep(wheel)};
    h.sendAbs(r);
}

void kvmReleaseAll(KvmHid &h) {
    h.mods = 0;
    memset(h.keys, 0, 6);
    kbdReport(h);
    if (h.sendRel) {
        uint8_t r[4] = {0, 0, 0, 0};
        h.sendRel(r);
    }
}
