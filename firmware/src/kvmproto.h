// Cardputer-KVM - PiKVM "serial HID" protocol (the same as the official Pico HID)
// Pure logic, no Arduino: it can be tested on a PC.
#pragma once
#include <stdint.h>

#define KVM_MOUSE_ABS 0x08
#define KVM_MOUSE_REL 0x10

struct KvmHid {
    uint8_t mods = 0;
    uint8_t keys[6] = {0};
    uint8_t buttons = 0;
    int16_t absX = 0, absY = 0;
    uint8_t mouseMode = KVM_MOUSE_ABS;
    uint8_t leds = 0;          // from the PC: bit0 Num, bit1 Caps, bit2 Scroll
    bool usbOnline = false;    // the PC has configured the USB devices
    // outputs (USB reports)
    void (*sendKbd)(const uint8_t r[8]) = nullptr;
    void (*sendAbs)(const uint8_t r[6]) = nullptr;
    void (*sendRel)(const uint8_t r[4]) = nullptr;
    // statistics
    uint32_t okCount = 0, errCount = 0;
};

struct KvmFramer {
    uint8_t buf[8];
    uint8_t idx = 0;
    uint32_t lastMs = 0;
    uint8_t prevCode = 0x24;  // RESP_NONE
};

uint16_t kvmCrc16(const uint8_t *buf, int len);
uint8_t kvmHandle(KvmHid &h, const uint8_t d[8]);
void kvmBuildResponse(const KvmHid &h, uint8_t code, uint8_t out[8]);
// One byte from the serial link: true if 'resp' holds a response to send
bool kvmFeed(KvmHid &h, KvmFramer &f, uint8_t b, uint32_t nowMs, uint8_t resp[8]);
// Commands from the Cardputer web page (not going through PiKVM)
void kvmKey(KvmHid &h, uint8_t mcu, bool down);       // key, PiKVM MCU code (keymap.csv)
// Relative mouse with the given buttons (bit0 left, bit1 right, bit2 middle): large moves
// are split into steps of 127. Always uses the relative interface.
void kvmRelMouse(KvmHid &h, uint8_t buttons, int dx, int dy, int wheel);
// Absolute mouse (x, y 0..32767) on the absolute interface
void kvmAbsMouse(KvmHid &h, uint8_t buttons, uint16_t x, uint16_t y, int wheel);
void kvmReleaseAll(KvmHid &h);                         // keyboard and mouse buttons released
// Call often: true if a frame was left half-received (100 ms timeout)
bool kvmTimeout(KvmHid &h, KvmFramer &f, uint32_t nowMs, uint8_t resp[8]);
