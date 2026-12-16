#include "ble.h"
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <NimBLEHIDDevice.h>
#include <string.h>

// Same reports as the USB interfaces, with a Report ID in front: 1 keyboard, 2 relative mouse, 3 absolute
static const uint8_t REPORT_MAP[] = {
    // keyboard
    0x05,0x01,0x09,0x06,0xa1,0x01,0x85,0x01,0x05,0x07,0x19,0xe0,0x29,0xe7,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x08,0x81,0x02,0x95,0x01,0x75,0x08,0x81,0x03,0x95,0x05,0x75,0x01,0x05,0x08,
    0x19,0x01,0x29,0x05,0x91,0x02,0x95,0x01,0x75,0x03,0x91,0x03,0x95,0x06,0x75,0x08,0x15,0x00,
    0x25,0x65,0x05,0x07,0x19,0x00,0x29,0x65,0x81,0x00,0xc0,
    // relative mouse
    0x05,0x01,0x09,0x02,0xa1,0x01,0x85,0x02,0x09,0x01,0xa1,0x00,0x05,0x09,0x19,0x01,0x29,0x08,
    0x15,0x00,0x25,0x01,0x95,0x08,0x75,0x01,0x81,0x02,0x05,0x01,0x09,0x30,0x09,0x31,0x09,0x38,
    0x15,0x81,0x25,0x7f,0x75,0x08,0x95,0x03,0x81,0x06,0xc0,0xc0,
    // absolute mouse
    0x05,0x01,0x09,0x02,0xa1,0x01,0x85,0x03,0x09,0x01,0xa1,0x00,0x05,0x09,0x19,0x01,0x29,0x08,
    0x15,0x00,0x25,0x01,0x95,0x08,0x75,0x01,0x81,0x02,0x05,0x01,0x09,0x30,0x09,0x31,0x16,0x00,
    0x00,0x26,0xff,0x7f,0x75,0x10,0x95,0x02,0x81,0x02,0x09,0x38,0x15,0x81,0x25,0x7f,0x75,0x08,
    0x95,0x01,0x81,0x06,0xc0,0xc0,
};

static bool s_active = false, s_hidOut = false;
static NimBLEServer *s_srv = nullptr;
static NimBLEHIDDevice *s_hid = nullptr;
static NimBLECharacteristic *s_inKbd = nullptr, *s_inRel = nullptr, *s_inAbs = nullptr;
static volatile uint8_t s_leds = 0;
static volatile int s_hidConns = 0;   // encrypted links (the PC)

// mouse accumulated between sends (Bluetooth handles ~125 reports per second).
// All bleSend*/bleTick functions run in the loop: no locking between tasks.
static int32_t s_rdx = 0, s_rdy = 0, s_rw = 0;
static uint8_t s_rbtn = 0;
static bool s_absDirty = false;
static uint8_t s_abs[6];
static uint32_t s_lastSend = 0;

class SrvCb : public NimBLEServerCallbacks {
    void onDisconnect(NimBLEServer *, ble_gap_conn_desc *desc) override {
        if (desc->sec_state.encrypted && s_hidConns > 0) s_hidConns--;
        NimBLEDevice::startAdvertising();
    }
    void onAuthenticationComplete(ble_gap_conn_desc *desc) override {
        if (desc->sec_state.encrypted) s_hidConns++;
    }
};

class LedCb : public NimBLECharacteristicCallbacks {
    void onWrite(NimBLECharacteristic *c) override {
        std::string v = c->getValue();
        if (!v.empty()) s_leds = (uint8_t)v[0];
    }
};

void bleBegin(const char *name) {
    if (s_active) return;
    s_hidOut = true;
    NimBLEDevice::init(name);
    NimBLEDevice::setPower(ESP_PWR_LVL_P9);
    // "Just Works" pairing with bonding (like any Bluetooth keyboard)
    NimBLEDevice::setSecurityAuth(true, false, true);
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
    s_srv = NimBLEDevice::createServer();
    s_srv->setCallbacks(new SrvCb());
    NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();

    {
        s_hid = new NimBLEHIDDevice(s_srv);
        s_hid->manufacturer()->setValue("M5Stack");
        s_hid->pnp(0x02, 0x303A, 0x4004, 0x0100);
        s_hid->hidInfo(0x00, 0x02);
        s_hid->reportMap((uint8_t *)REPORT_MAP, sizeof(REPORT_MAP));
        s_inKbd = s_hid->inputReport(1);
        s_hid->outputReport(1)->setCallbacks(new LedCb());
        s_inRel = s_hid->inputReport(2);
        s_inAbs = s_hid->inputReport(3);
        s_hid->setBatteryLevel(100);
        s_hid->startServices();
        adv->setAppearance(0x03C0);   // generic HID device (keyboard + mouse)
        adv->addServiceUUID(s_hid->hidService()->getUUID());
    }
    adv->setName(name);
    adv->start();
    s_active = true;
}

bool bleActive() { return s_active; }
bool bleHidConnected() { return s_hidOut && s_hidConns > 0; }
uint8_t bleLeds() { return s_leds; }

void bleSendKbd(const uint8_t r[8]) {
    if (!bleHidConnected() || !s_inKbd) return;
    s_inKbd->setValue(r, 8);
    s_inKbd->notify();
}

static int32_t cl127(int32_t v) { return v > 127 ? 127 : (v < -127 ? -127 : v); }

static void sendRelNow() {         // one report with the accumulated motion (at most 127 per axis)
    int32_t sx = cl127(s_rdx), sy = cl127(s_rdy), sw = cl127(s_rw);
    s_rdx -= sx; s_rdy -= sy; s_rw -= sw;
    uint8_t r[4] = {s_rbtn, (uint8_t)(int8_t)sx, (uint8_t)(int8_t)sy, (uint8_t)(int8_t)sw};
    s_inRel->setValue(r, 4);
    s_inRel->notify();
}

void bleSendRel(const uint8_t r[4]) {
    if (!bleHidConnected()) return;
    if (r[0] != s_rbtn) {
        while (s_rdx || s_rdy || s_rw) sendRelNow();   // first the motion, then the button change
        s_rbtn = r[0];
        s_rdx = (int8_t)r[1]; s_rdy = (int8_t)r[2]; s_rw = (int8_t)r[3];
        sendRelNow();
        s_lastSend = millis();
        return;
    }
    s_rdx += (int8_t)r[1];
    s_rdy += (int8_t)r[2];
    s_rw += (int8_t)r[3];
}

void bleSendAbs(const uint8_t r[6]) {
    if (!bleHidConnected()) return;
    bool now = r[0] != s_abs[0] || (int8_t)r[5];
    memcpy(s_abs, r, 6);
    s_absDirty = true;
    if (now) { s_lastSend = 0; bleTick(); }
}

void bleTick() {
    if (!bleHidConnected()) { s_absDirty = false; s_rdx = s_rdy = s_rw = 0; return; }
    if (s_lastSend && millis() - s_lastSend < 8) return;
    bool sent = false;
    if (s_rdx || s_rdy || s_rw) { sendRelNow(); sent = true; }
    if (s_absDirty) {
        s_absDirty = false;
        s_inAbs->setValue(s_abs, 6);
        s_inAbs->notify();
        sent = true;
    }
    if (sent) s_lastSend = millis();
}
