// Cardputer-KVM - smooth mouse for commands from the web page / Bluetooth.
// Moves arrive in chunks (~60 per second, sometimes bunched up by WiFi): here they are spread
// into small steps at 1000 Hz, like a real mouse. Pure logic, testable on a PC.
#pragma once
#include "kvmproto.h"

struct KvmSmooth {
    // relative: motion still to deliver
    int32_t rdx = 0, rdy = 0;
    int32_t rw = 0;
    uint8_t rbtn = 0;
    // absolute: sent position (cx, cy) chasing the requested one (tx, ty)
    bool absHave = false;
    int32_t tx = 0, ty = 0, cx = 0, cy = 0;
    uint8_t abtn = 0;
};

void smRel(KvmHid &h, KvmSmooth &s, uint8_t buttons, int dx, int dy, int wheel);
void smAbs(KvmHid &h, KvmSmooth &s, uint8_t buttons, uint16_t x, uint16_t y, int wheel);
void smTick(KvmHid &h, KvmSmooth &s);     // every millisecond
void smReset(KvmSmooth &s);
