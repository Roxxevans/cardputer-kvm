// Cardputer-KVM - custom HID class driver for TinyUSB 0.16 inside Arduino-ESP32 2.x.
// Arduino's TinyUSB is built with a single HID interface, but BIOSes want a standalone
// "boot" keyboard: this driver handles three independent HID interfaces, with the same
// descriptors as PiKVM's Pico HID.
#include <Arduino.h>
#include "esp32-hal-tinyusb.h"
#include "device/usbd_pvt.h"
#include "class/hid/hid.h"
#include "freertos/FreeRTOS.h"
#include "hidusb.h"

#define NITF 3
#define QLEN 32

static const uint8_t DESC_KBD[] = {
    0x05,0x01,0x09,0x06,0xa1,0x01,0x05,0x07,0x19,0xe0,0x29,0xe7,0x15,0x00,0x25,0x01,0x75,0x01,
    0x95,0x08,0x81,0x02,0x95,0x01,0x75,0x08,0x81,0x03,0x95,0x05,0x75,0x01,0x05,0x08,0x19,0x01,
    0x29,0x05,0x91,0x02,0x95,0x01,0x75,0x03,0x91,0x03,0x95,0x06,0x75,0x08,0x15,0x00,0x25,0x65,
    0x05,0x07,0x19,0x00,0x29,0x65,0x81,0x00,0xc0};
static const uint8_t DESC_ABS[] = {  // = PH_USB_MOUSE_ABS_DESC
    0x05,0x01,0x09,0x02,0xa1,0x01,0x09,0x01,0xa1,0x00,0x05,0x09,0x19,0x01,0x29,0x08,0x15,0x00,
    0x25,0x01,0x95,0x08,0x75,0x01,0x81,0x02,0x05,0x01,0x09,0x30,0x09,0x31,0x16,0x00,0x00,0x26,
    0xff,0x7f,0x75,0x10,0x95,0x02,0x81,0x02,0x09,0x38,0x15,0x81,0x25,0x7f,0x75,0x08,0x95,0x01,
    0x81,0x06,0xc0,0xc0};
static const uint8_t DESC_REL[] = {  // = PH_USB_MOUSE_REL_DESC
    0x05,0x01,0x09,0x02,0xa1,0x01,0x09,0x01,0xa1,0x00,0x05,0x09,0x19,0x01,0x29,0x08,0x15,0x00,
    0x25,0x01,0x95,0x08,0x75,0x01,0x81,0x02,0x05,0x01,0x09,0x30,0x09,0x31,0x09,0x38,0x15,0x81,
    0x25,0x7f,0x75,0x08,0x95,0x03,0x81,0x06,0xc0,0xc0};

static const uint8_t *s_desc[NITF]  = {DESC_KBD, DESC_ABS, DESC_REL};
static const uint16_t s_dlen[NITF]  = {sizeof(DESC_KBD), sizeof(DESC_ABS), sizeof(DESC_REL)};
static const uint8_t s_bootp[NITF]  = {HID_ITF_PROTOCOL_KEYBOARD, HID_ITF_PROTOCOL_NONE, HID_ITF_PROTOCOL_MOUSE};
static const uint8_t s_rlen[NITF]   = {8, 6, 4};

static uint8_t s_itfBase = 0xFF;
static uint8_t s_ep[NITF];
static uint8_t s_proto[NITF] = {1, 1, 1};   // 1 = report protocol, 0 = boot
static uint8_t s_idle[NITF];
static uint8_t s_last[NITF][8];
static uint8_t s_tx[NITF][8] __attribute__((aligned(4)));
static uint8_t s_ctrl[8] __attribute__((aligned(4)));
static volatile uint8_t s_leds = 0;

static uint8_t s_q[NITF][QLEN][8];
static volatile uint8_t s_qh[NITF], s_qt[NITF];
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

uint8_t hidUsbLeds() { return s_leds; }
bool hidUsbMounted() { return tud_mounted(); }
bool hidUsbSuspended() { return tud_suspended(); }

static bool qpop(int i, uint8_t *r) {
    bool ok = false;
    taskENTER_CRITICAL(&s_mux);
    if (s_qh[i] != s_qt[i]) {
        memcpy(r, s_q[i][s_qt[i]], 8);
        s_qt[i] = (s_qt[i] + 1) % QLEN;
        ok = true;
    }
    taskEXIT_CRITICAL(&s_mux);
    return ok;
}

static void kick(int i) {
    if (!s_ep[i] || !tud_ready()) return;
    if (!usbd_edpt_claim(0, s_ep[i])) return;   // busy: restarts when the transfer completes
    uint8_t r[8];
    if (!qpop(i, r)) {
        usbd_edpt_release(0, s_ep[i]);
        return;
    }
    memcpy(s_tx[i], r, 8);
    memcpy(s_last[i], r, 8);
    uint16_t len = s_rlen[i];
    if (i == HID_REL && s_proto[i] == 0) len = 3;   // mouse in boot protocol (BIOS): 3 bytes
    if (!usbd_edpt_xfer(0, s_ep[i], s_tx[i], len)) usbd_edpt_release(0, s_ep[i]);
}

void hidUsbSend(int i, const uint8_t *report) {
    if (i < 0 || i >= NITF) return;
    if (tud_suspended()) tud_remote_wakeup();
    if (!tud_mounted()) return;
    taskENTER_CRITICAL(&s_mux);
    uint8_t n = (s_qh[i] + 1) % QLEN;
    if (n != s_qt[i]) {
        memset(s_q[i][s_qh[i]], 0, 8);
        memcpy(s_q[i][s_qh[i]], report, s_rlen[i]);
        s_qh[i] = n;
    }
    taskEXIT_CRITICAL(&s_mux);
    kick(i);
}

void hidUsbPoll() {
    for (int i = 0; i < NITF; i++) kick(i);
}

// ---------------------------------------------------------------------------
// Class driver
// ---------------------------------------------------------------------------
static int idxFromItf(uint16_t itf) {
    if (s_itfBase == 0xFF || itf < s_itfBase || itf >= s_itfBase + NITF) return -1;
    return itf - s_itfBase;
}

static void drv_init(void) {}

static void drv_reset(uint8_t rhport) {
    (void)rhport;
    for (int i = 0; i < NITF; i++) {
        s_ep[i] = 0;
        s_proto[i] = 1;
        s_qh[i] = s_qt[i] = 0;
    }
}

static uint16_t drv_open(uint8_t rhport, tusb_desc_interface_t const *d, uint16_t max_len) {
    if (d->bInterfaceClass != TUSB_CLASS_HID) return 0;
    int i = idxFromItf(d->bInterfaceNumber);
    if (i < 0) return 0;
    uint16_t len = sizeof(tusb_desc_interface_t);
    uint8_t const *p = tu_desc_next(d);
    if (tu_desc_type(p) != HID_DESC_TYPE_HID) return 0;
    len += tu_desc_len(p);
    p = tu_desc_next(p);
    if (tu_desc_type(p) != TUSB_DESC_ENDPOINT || len + tu_desc_len(p) > max_len) return 0;
    if (!usbd_edpt_open(rhport, (tusb_desc_endpoint_t const *)p)) return 0;
    s_ep[i] = ((tusb_desc_endpoint_t const *)p)->bEndpointAddress;
    len += tu_desc_len(p);
    return len;
}

static bool drv_control(uint8_t rhport, uint8_t stage, tusb_control_request_t const *req) {
    if (req->bmRequestType_bit.recipient != TUSB_REQ_RCPT_INTERFACE) return false;
    int i = idxFromItf(req->wIndex);
    if (i < 0) return false;

    if (req->bmRequestType_bit.type == TUSB_REQ_TYPE_STANDARD) {
        if (req->bRequest != TUSB_REQ_GET_DESCRIPTOR) return false;
        if (stage != CONTROL_STAGE_SETUP) return true;
        uint8_t type = req->wValue >> 8;
        if (type == HID_DESC_TYPE_REPORT) return tud_control_xfer(rhport, req, (void *)s_desc[i], s_dlen[i]);
        if (type == HID_DESC_TYPE_HID) {
            static uint8_t hd[9];
            const uint8_t t[9] = {9, HID_DESC_TYPE_HID, 0x11, 0x01, 0, 1, HID_DESC_TYPE_REPORT,
                                  (uint8_t)(s_dlen[i] & 0xFF), (uint8_t)(s_dlen[i] >> 8)};
            memcpy(hd, t, 9);
            return tud_control_xfer(rhport, req, hd, 9);
        }
        return false;
    }
    if (req->bmRequestType_bit.type != TUSB_REQ_TYPE_CLASS) return false;

    switch (req->bRequest) {
        case HID_REQ_CONTROL_GET_REPORT:
            if (stage == CONTROL_STAGE_SETUP) {
                memcpy(s_ctrl, s_last[i], 8);
                return tud_control_xfer(rhport, req, s_ctrl, s_rlen[i] < req->wLength ? s_rlen[i] : req->wLength);
            }
            return true;
        case HID_REQ_CONTROL_SET_REPORT:
            if (stage == CONTROL_STAGE_SETUP) {
                uint16_t n = req->wLength > sizeof(s_ctrl) ? sizeof(s_ctrl) : req->wLength;
                return tud_control_xfer(rhport, req, s_ctrl, n);
            }
            if (stage == CONTROL_STAGE_DATA && i == HID_KBD && req->wLength >= 1) s_leds = s_ctrl[0];
            return true;
        case HID_REQ_CONTROL_GET_IDLE:
            if (stage == CONTROL_STAGE_SETUP) {
                s_ctrl[0] = s_idle[i];
                return tud_control_xfer(rhport, req, s_ctrl, 1);
            }
            return true;
        case HID_REQ_CONTROL_SET_IDLE:
            if (stage == CONTROL_STAGE_SETUP) {
                s_idle[i] = req->wValue >> 8;
                return tud_control_status(rhport, req);
            }
            return true;
        case HID_REQ_CONTROL_GET_PROTOCOL:
            if (stage == CONTROL_STAGE_SETUP) {
                s_ctrl[0] = s_proto[i];
                return tud_control_xfer(rhport, req, s_ctrl, 1);
            }
            return true;
        case HID_REQ_CONTROL_SET_PROTOCOL:
            if (stage == CONTROL_STAGE_SETUP) {
                s_proto[i] = (uint8_t)req->wValue;
                return tud_control_status(rhport, req);
            }
            return true;
    }
    return false;
}

static bool drv_xfer(uint8_t rhport, uint8_t ep, xfer_result_t result, uint32_t n) {
    (void)rhport; (void)result; (void)n;
    for (int i = 0; i < NITF; i++)
        if (ep == s_ep[i]) kick(i);
    return true;
}

static const usbd_class_driver_t s_drv = {
#if CFG_TUSB_DEBUG >= CFG_TUD_LOG_LEVEL
    .name = "KVMHID",
#endif
    .init = drv_init,
    .reset = drv_reset,
    .open = drv_open,
    .control_xfer_cb = drv_control,
    .xfer_cb = drv_xfer,
    .sof = NULL,
};

extern "C" usbd_class_driver_t const *usbd_app_driver_get_cb(uint8_t *count) {
    *count = 1;
    return &s_drv;
}

static uint16_t descCb(uint8_t *dst, uint8_t *itf) {
    s_itfBase = *itf;
    uint16_t total = 0;
    for (int i = 0; i < NITF; i++) {
        uint8_t ep = tinyusb_get_free_in_endpoint();
        if (!ep) return 0;
        uint8_t d[TUD_HID_DESC_LEN] = {TUD_HID_DESCRIPTOR((uint8_t)(*itf + i), 0, s_bootp[i], s_dlen[i],
                                                          (uint8_t)(0x80 | ep), 8, 1)};
        memcpy(dst + total, d, TUD_HID_DESC_LEN);
        total += TUD_HID_DESC_LEN;
    }
    *itf += NITF;
    return total;
}

bool hidUsbBegin() {
    return tinyusb_enable_interface(USB_INTERFACE_CUSTOM, NITF * TUD_HID_DESC_LEN, descCb) == ESP_OK;
}
