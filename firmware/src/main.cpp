// Cardputer-KVM - the M5Stack Cardputer ADV as a USB (or Bluetooth) keyboard + mouse for a KVM.
//
// Inputs, all active at the same time:
//   1) PiKVM over WiFi: TCP port 5005, speaking kvmd's "serial HID" protocol (Pico HID). On the Pi,
//      cardkvm-net exposes this port as a virtual serial device that kvmd uses as if it were a cable.
//      Only one Pi is accepted: the first one that connects (pairing).
//   2) The built-in web page: http://<Cardputer IP>, protected by the PIN shown on screen.
//      Keyboard and mouse over a WebSocket (port 81); video from an HDMI-USB dongle on the viewing
//      computer (webcam API) or from PiKVM (cardkvm-video on the Pi).
//   3) The Cardputer's own keyboard (local keyboard mode, also while watching the PC preview).
//
// Output: the Cardputer's USB-C port to the target PC, or Bluetooth LE (menu, needs a restart).
// Preview: the Pi prepares a small picture of the PC screen (/preview) shown on the Cardputer.
//
// UI: Enter opens the menu. Shortcuts on the home screen:
//   opt        local keyboard (Cardputer keys go to the PC)
//   opt + W    network        opt + P   forget the paired Pi     opt + N   new web PIN
//   opt + M    PiKVM mouse absolute/relative                     opt + R   restart

#include <Arduino.h>
#include <M5Cardputer.h>
#include <WiFi.h>
#include <Preferences.h>
#include "esp_mac.h"
#include "USB.h"
#include <vector>
#include "hidusb.h"
#include "kvmproto.h"
#include <WebServer.h>
#include <WebSocketsServer.h>
#include "webpage.h"

#define CARDKVM_VERSION "1.0.1"
// Short device names (hotspot, Bluetooth, mDNS cardkvm.local) stay "CardKVM-XXXX": they fit the
// screen and keep working with Pis already set up for the hotspot
#include "smooth.h"
#include "ble.h"
#include "dhcpcore.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include <ESPmDNS.h>

#define NET_PORT 5005

static const uint16_t COL_BG     = TFT_BLACK;
static const uint16_t COL_TEXT   = TFT_WHITE;
static const uint16_t COL_ACCENT = 0x07FF;
static const uint16_t COL_DIM    = 0x8410;
static const uint16_t COL_OK     = TFT_GREEN;
static const uint16_t COL_WARN   = TFT_YELLOW;
static const uint16_t COL_ERR    = TFT_RED;
static const uint16_t COL_SEL_BG = 0x18E3;

M5Canvas canvas(&M5Cardputer.Display);
Preferences prefs;

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
struct Input {
    bool up = false, down = false, left = false, right = false;
    bool enter = false, back = false, bksp = false, tab = false;
    String text;
    bool any = false;
};

static Input stateToInput(const Keyboard_Class::KeysState &st) {
    Input in;
    in.any   = true;
    in.up    = st.up;
    in.down  = st.down;
    in.left  = st.left;
    in.right = st.right;
    in.enter = st.enter;
    in.bksp  = st.backspace || st.del;
    in.back  = st.esc;
    in.tab   = st.tab;
    for (char c : st.word) in.text += c;
    return in;
}

// called from every UI loop: keeps USB, PiKVM and the web page alive
static void (*uiIdle)() = nullptr;

// ---- power: the screen dims and then turns off when no Cardputer key is pressed ----
static uint32_t lastKeyMs = 0;
static uint8_t scrState = 0;            // 0 on, 1 dimmed, 2 off
static bool keepScreenOn = false;       // PC preview: the screen never turns off
static uint16_t dimSec = 30, offSec = 120;   // 0 = never (Menu > Power)
static const uint8_t BRIGHT = 90, BRIGHT_DIM = 20;

static void screenOn() {
    if (scrState == 2) {
        setCpuFrequencyMhz(240);
        M5Cardputer.Display.wakeup();
    }
    if (scrState) M5Cardputer.Display.setBrightness(BRIGHT);
    scrState = 0;
}

// a key was pressed: true if it only woke the screen up (then it does nothing else)
static bool powerKey(bool swallow = true) {
    lastKeyMs = millis();
    bool wasOff = scrState == 2;
    screenOn();
    return wasOff && swallow;
}

static void screenTick() {
    if (keepScreenOn) { lastKeyMs = millis(); if (scrState) screenOn(); return; }
    uint32_t idle = millis() - lastKeyMs;
    if (offSec && idle > offSec * 1000UL) {
        if (scrState != 2) {
            M5Cardputer.Display.setBrightness(0);
            M5Cardputer.Display.sleep();
            setCpuFrequencyMhz(160);     // plenty for keyboard, mouse and WiFi; back to 240 with the screen
            scrState = 2;
        }
    } else if (dimSec && idle > dimSec * 1000UL) {
        if (scrState == 0) { M5Cardputer.Display.setBrightness(BRIGHT_DIM); scrState = 1; }
    }
}

static Input readInput() {
    if (uiIdle) uiIdle();
    M5Cardputer.update();
    if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed() && !powerKey())
        return stateToInput(M5Cardputer.Keyboard.keysState());
    return Input();
}

static void menuKeys(Input &in) {
    for (size_t i = 0; i < in.text.length(); i++) {
        char c = in.text[i];
        if (c == ';') in.up = true;
        else if (c == '.') in.down = true;
        else if (c == '`') in.back = true;
    }
}

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------
static void header(const String &title, const String &right = "") {
    canvas.fillSprite(COL_BG);
    canvas.setTextDatum(middle_left);
    canvas.setTextColor(COL_ACCENT, COL_BG);
    canvas.drawString(title, 6, 9);
    if (right.length()) {
        canvas.setTextDatum(middle_right);
        canvas.setTextColor(COL_DIM, COL_BG);
        canvas.drawString(right, canvas.width() - 6, 9);
    }
    canvas.drawFastHLine(4, 19, canvas.width() - 8, COL_ACCENT);
    canvas.setTextDatum(top_left);
    canvas.setTextColor(COL_TEXT, COL_BG);
}

static void footer(const String &hint) {
    canvas.setTextColor(COL_DIM, COL_BG);
    canvas.setTextDatum(bottom_left);
    canvas.drawString(hint, 4, canvas.height() - 1);
    canvas.setTextDatum(top_left);
    canvas.setTextColor(COL_TEXT, COL_BG);
}

static void message(const String &title, const String &l1, const String &l2 = "", uint16_t col = COL_TEXT) {
    header(title);
    canvas.setTextColor(col, COL_BG);
    canvas.drawString(l1, 4, 34);
    canvas.setTextColor(COL_TEXT, COL_BG);
    if (l2.length()) canvas.drawString(l2, 4, 56);
    canvas.pushSprite(0, 0);
}

static void waitKey() {
    while (!readInput().any) delay(10);
}

static String fit(const String &s, int maxW) {
    if (canvas.textWidth(s) <= maxW) return s;
    String t = s;
    while (t.length() > 1 && canvas.textWidth(t + "~") > maxW) t.remove(t.length() - 1);
    return t + "~";
}

static int menu(const String &title, const std::vector<String> &items, const String &hint = ";. move  Enter ok  ` back", int start = 0) {
    if (items.empty()) return -1;
    int sel = (start >= 0 && start < (int)items.size()) ? start : 0, top = 0;
    const int rowH = 23, firstY = 24;
    const int visible = (canvas.height() - firstY - 14) / rowH;
    bool redraw = true;
    while (true) {
        if (redraw) {
            if (sel < top) top = sel;
            if (sel >= top + visible) top = sel - visible + 1;
            header(title, String(sel + 1) + "/" + String(items.size()));
            for (int i = 0; i < visible && top + i < (int)items.size(); i++) {
                int idx = top + i;
                int y   = firstY + i * rowH;
                if (idx == sel) {
                    canvas.fillRoundRect(4, y, canvas.width() - 8, rowH - 3, 5, COL_ACCENT);
                    canvas.setTextColor(COL_BG, COL_ACCENT);
                } else {
                    canvas.drawRoundRect(4, y, canvas.width() - 8, rowH - 3, 5, COL_SEL_BG);
                    canvas.setTextColor(COL_TEXT, COL_BG);
                }
                canvas.setTextDatum(middle_left);
                canvas.drawString(fit(items[idx], canvas.width() - 24), 12, y + (rowH - 3) / 2);
                canvas.setTextDatum(top_left);
            }
            canvas.setTextColor(COL_TEXT, COL_BG);
            footer(hint);
            canvas.pushSprite(0, 0);
            redraw = false;
        }
        Input in = readInput();
        if (!in.any) { delay(5); continue; }
        menuKeys(in);
        for (size_t i = 0; i < in.text.length(); i++) {
            char c = in.text[i];
            if (c >= '1' && c <= '9' && (c - '1') < (int)items.size()) return c - '1';
        }
        if (in.enter) return sel;
        if (in.back) return -1;
        if (in.up)   { sel = (sel - 1 + items.size()) % items.size(); redraw = true; }
        if (in.down) { sel = (sel + 1) % items.size(); redraw = true; }
    }
}

static bool textInput(const String &title, const String &label, String &value, bool allowEmpty = true) {
    bool redraw = true;
    while (true) {
        if (redraw) {
            header(title);
            canvas.setTextColor(COL_DIM, COL_BG);
            canvas.drawString(fit(label, canvas.width() - 8), 4, 24);
            canvas.setTextColor(COL_TEXT, COL_BG);
            canvas.drawRect(2, 44, canvas.width() - 4, 22, COL_ACCENT);
            String shown = value + "_";
            while (canvas.textWidth(shown) > canvas.width() - 12 && shown.length() > 1) shown.remove(0, 1);
            canvas.drawString(shown, 6, 48);
            footer("Enter ok  Backspace del  fn+` cancel");
            canvas.pushSprite(0, 0);
            redraw = false;
        }
        Input in = readInput();
        if (!in.any) { delay(10); continue; }
        if (in.back) return false;
        if (in.enter && (allowEmpty || value.length())) return true;
        if (in.bksp && value.length()) { value.remove(value.length() - 1); redraw = true; }
        if (in.text.length()) { value += in.text; redraw = true; }
    }
}


// ---------------------------------------------------------------------------
// Network
// ---------------------------------------------------------------------------
static bool apUp = false;
static String curSsid, apSsid, apPass;
static uint8_t apMax = 4;          // hotspot slots: devices connected at the same time (1-8)
static void dhcpStart();
static void dhcpStop();
static void wifiCmd(uint8_t num, const String &m);
static String wifiJson();

static bool staUp() { return !apUp && WiFi.status() == WL_CONNECTED; }

static void networkMenu(bool allowCancel);   // Network menu (further down)
static bool staConnected() { return (WiFi.getMode() & WIFI_MODE_STA) && WiFi.status() == WL_CONNECTED; }

static void startAP() {
    prefs.begin("cardkvm", false);
    apPass = prefs.getString("appass", "");
    if (apPass.length() < 8) {
        const char *cs = "abcdefghjkmnpqrstuvwxyz23456789";
        apPass = "";
        for (int i = 0; i < 8; i++) apPass += cs[esp_random() % strlen(cs)];
        prefs.putString("appass", apPass);
    }
    prefs.putString("mode", "ap");
    apMax = prefs.getUChar("apmax", 4);
    if (apMax < 1 || apMax > 8) apMax = 4;
    prefs.end();
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    char buf[24];
    snprintf(buf, sizeof(buf), "CardKVM-%02X%02X", mac[4], mac[5]);
    apSsid = buf;
    WiFi.disconnect(true);
    WiFi.mode(WIFI_AP);
    WiFi.setSleep(false);
    dhcpStop();
    WiFi.softAP(apSsid.c_str(), apPass.c_str(), 6, 0, apMax);
    apUp = true;
    delay(200);
    dhcpStart();   // our own DHCP server, with reservations
}

// ---------------------------------------------------------------------------
// KVM
// ---------------------------------------------------------------------------
static KvmHid kvm;
static KvmFramer netPk;
static uint32_t lastNetMs = 0;
static bool localKbd = false;
static WiFiServer server(NET_PORT);
static WiFiClient netClient;
static String pairedIp;   // IP of the paired Pi
static String piVideoTok, piVideoPort;   // PiKVM video code, sent by the Pi when it connects
static String netLine;
static String rejectedIp; // last rejected IP (shown on screen)
static uint32_t rejectedMs = 0;
static String flashMsg;

// --- web page ---
static WebServer http(80);
static WebSocketsServer ws(81);
static String webPin;
static bool webAuth[WEBSOCKETS_SERVER_CLIENT_MAX];
static uint32_t webOpenMs[WEBSOCKETS_SERVER_CLIENT_MAX];   // when the socket opened (0 = closed)
static uint8_t webFails = 0;
static uint32_t webLockUntil = 0, lastWebMs = 0;

static void newWebPin(bool save) {
    char b[8];
    snprintf(b, sizeof(b), "%06lu", (unsigned long)(esp_random() % 1000000UL));
    webPin = b;
    if (save) {
        prefs.begin("cardkvm", false);
        prefs.putString("webpin", webPin);
        prefs.end();
    }
}

static int webClients() {
    int n = 0;
    for (int i = 0; i < WEBSOCKETS_SERVER_CLIENT_MAX; i++) n += webAuth[i];
    return n;
}

static KvmSmooth smooth;
static uint32_t lastSmoothUs = 0;

// PIN check: true = authorized
static bool checkPin(const uint8_t *data, size_t len, const char *&reply) {
    String m((const char *)data, len);
    reply = nullptr;
    if (!m.startsWith("PIN:")) return false;
    if (millis() < webLockUntil) { reply = "WAIT"; return false; }
    if (m.substring(4) == webPin) { webFails = 0; reply = "OK"; return true; }
    if (++webFails >= 5) { webFails = 0; webLockUntil = millis() + 30000; }
    reply = "NO";
    return false;
}

// binary command from the page: 1 key, 2 relative mouse, 3 release all, 4 absolute mouse
static void ctlCommand(const uint8_t *data, size_t len) {
    if (len < 1) return;
    lastWebMs = millis();
    if (data[0] == 1 && len >= 3) {
        kvmKey(kvm, data[1], data[2] != 0);
    } else if (data[0] == 2 && len >= 7) {
        int dx = (int16_t)(data[2] | (data[3] << 8));
        int dy = (int16_t)(data[4] | (data[5] << 8));
        smRel(kvm, smooth, data[1], dx, dy, (int8_t)data[6]);
    } else if (data[0] == 4 && len >= 7) {
        smAbs(kvm, smooth, data[1], data[2] | (data[3] << 8), data[4] | (data[5] << 8), (int8_t)data[6]);
    } else if (data[0] == 3) {
        kvmReleaseAll(kvm);
        smReset(smooth);
    }
}

static void releaseFromRemote() {      // a remote client went away: no keys left pressed
    kvmReleaseAll(kvm);
    smReset(smooth);
}

// ---- battery: smoothed level; with a low battery and no USB power the Pi is shut down cleanly ----
static int batPct = -1;                 // -1 = unknown
static bool piLowOff = true;            // Menu > Power
static const int PI_LOW_PCT = 10;
static bool piOffSent = false;

static bool outBt = false;
static void flash(const String &m);
static void batteryTick() {
    static uint32_t t = 0, lowSince = 0;
    if (batPct >= 0 && millis() - t < 5000) return;
    t = millis();
    int v = M5.Power.getBatteryLevel();
    if (v < 0 || v > 100) return;
    batPct = batPct < 0 ? v : (batPct * 3 + v + 2) / 4;
    // on battery = the PC does not answer over USB (off, or a plain charger). A short PC restart does
    // not count: the level has to stay low for a minute
    bool onBattery = outBt || !hidUsbMounted();
    if (!piLowOff || piOffSent || !onBattery || batPct > PI_LOW_PCT) { lowSince = 0; return; }
    if (!lowSince) lowSince = millis() | 1;
    if (millis() - lowSince > 60000 && netClient && netClient.connected()) {
        netClient.print("CARDKVM-POWEROFF\n");     // the Pi runs poweroff: the SD card is safe
        piOffSent = true;
        flash("Battery low: Pi shut down");
    }
}

// status for the page (only after the PIN): PC connected, LEDs, Pi IP, PiKVM video code and port,
// battery %, Pi shut down for a low battery
static String statusText() {
    String ip = piVideoTok.length() ? (netClient && netClient.connected() ? netClient.remoteIP().toString() : pairedIp) : pairedIp;
    return "S," + String(kvm.usbOnline ? 1 : 0) + "," + String(kvm.leds) + "," + ip + "," + piVideoTok + "," + piVideoPort +
           "," + String(batPct) + "," + String(piOffSent ? 1 : 0);
}

static void onWs(uint8_t num, WStype_t type, uint8_t *data, size_t len) {
    if (num >= WEBSOCKETS_SERVER_CLIENT_MAX) return;
    switch (type) {
        case WStype_CONNECTED:
            webAuth[num] = false;
            webOpenMs[num] = millis() | 1;
            break;
        case WStype_DISCONNECTED:
            if (webAuth[num]) releaseFromRemote();
            webAuth[num] = false;
            webOpenMs[num] = 0;
            break;
        case WStype_TEXT: {
            const char *reply;
            bool wasAuth = webAuth[num];
            if (wasAuth && len >= 4 && memcmp(data, "WIFI", 4) == 0) {   // the Cardputer's network (from the page)
                wifiCmd(num, String((const char *)data, len));
                break;
            }
            if (checkPin(data, len, reply)) webAuth[num] = true;
            if (reply) ws.sendTXT(num, reply);
            if (webAuth[num]) {
                String st = statusText(); ws.sendTXT(num, st);
                if (!wasAuth) { String j = wifiJson(); ws.sendTXT(num, j); }
            }
            break;
        }
        case WStype_BIN:
            if (webAuth[num]) ctlCommand(data, len);
            break;
        default:
            break;
    }
}

static int remoteClients() { return webClients(); }

static bool serversUp = false;
static void webBegin();
// TCP for PiKVM and the web page: only with a network (with WiFi off lwIP is not ready)
static void startServers() {
    if (serversUp || WiFi.getMode() == WIFI_OFF) return;
    server.begin();
    server.setNoDelay(true);
    webBegin();
    serversUp = true;
}

static void webBegin() {
    // send_P streams the page from flash: send() would copy all ~56 KB into RAM at every load,
    // and after a while the fragmented heap had no room left (page and preview stopped working)
    http.on("/", []() { http.send_P(200, "text/html; charset=utf-8", WEB_PAGE, sizeof(WEB_PAGE) - 1); });
    // for the page looking for the Cardputer at its new address after a network change
    http.on("/id", []() {
        http.sendHeader("Access-Control-Allow-Origin", "*");
        http.sendHeader("Cache-Control", "no-store");
        http.send(200, "application/json", "{\"cardkvm\":1,\"version\":\"" CARDKVM_VERSION "\",\"name\":\"" + apSsid + "\"}");
    });
    http.onNotFound([]() { http.send(404, "text/plain", "404"); });
    http.begin();
    ws.begin();
    ws.onEvent(onWs);
    // a page that vanished without closing (phone gone, network changed) is noticed within ~15 s:
    // otherwise its slot (5 in all) stays taken and writes to it end up blocking the loop
    ws.enableHeartbeat(5000, 3000, 2);
}

// close the pages reached through the hotspot (apSide) or through the home network, before that
// interface goes away: they could not say goodbye and would stay as dead connections
static void dropWebClients(bool apSide) {
    IPAddress ap = WiFi.softAPIP();
    for (int i = 0; i < WEBSOCKETS_SERVER_CLIENT_MAX; i++) {
        if (!webOpenMs[i]) continue;
        IPAddress ip = ws.remoteIP(i);
        bool viaAp = ip[0] == ap[0] && ip[1] == ap[1] && ip[2] == ap[2];
        if (viaAp == apSide) ws.disconnect(i);
    }
}

static void webLoop() {
    static uint32_t lastStatus = 0;
    if (serversUp) {
        http.handleClient();
        ws.loop();
    }
    if (millis() - lastStatus > 1000) {
        lastStatus = millis();
        // a socket that never sends the PIN does not keep a slot for long
        for (int i = 0; i < WEBSOCKETS_SERVER_CLIENT_MAX; i++)
            if (webOpenMs[i] && !webAuth[i] && millis() - webOpenMs[i] > 60000) ws.disconnect(i);
        // periodic status for the page
        String st = statusText();
        for (int i = 0; i < WEBSOCKETS_SERVER_CLIENT_MAX; i++)
            if (webAuth[i]) ws.sendTXT(i, st);
    }
}
static uint32_t flashMs = 0;

// output to the PC: USB or Bluetooth (chosen from the menu, needs a restart)
static String btName;
static void route(int which, const uint8_t *r) {
    if (!outBt) { hidUsbSend(which, r); return; }
    if (which == HID_KBD) bleSendKbd(r);
    else if (which == HID_REL) bleSendRel(r);
    else bleSendAbs(r);
}
static void outKbd(const uint8_t r[8]) { if (!localKbd) route(HID_KBD, r); }
// last absolute mouse position sent to the PC (0..32767): the preview can follow it
static volatile uint16_t lastAbsX = 16384, lastAbsY = 16384;
static volatile uint32_t lastAbsMs = 0;
static void outAbs(const uint8_t r[6]) {
    lastAbsX = r[1] | (r[2] << 8);
    lastAbsY = r[3] | (r[4] << 8);
    lastAbsMs = millis();
    route(HID_ABS, r);
}
static void outRel(const uint8_t r[4]) { route(HID_REL, r); }

static void flash(const String &m) { flashMsg = m; flashMs = millis(); }

// ---------------------------------------------------------------------------
// Hotspot DHCP server with reservations (replaces the built-in one, which has none)
// ---------------------------------------------------------------------------
static DhcpCore dhcp;
static int dhcpSock = -1;
static bool dhcpResLoaded = false;
static bool piResDone = false;      // Pi's IP reserved once already (if the user removes it, it is not re-added)
static uint32_t dhcpCheckMs = 0;

static uint32_t upSec() { return (uint32_t)(esp_timer_get_time() / 1000000ULL); }
static esp_netif_t *apNetif() { return esp_netif_get_handle_from_ifkey("WIFI_AP_DEF"); }
static String ipStr(uint8_t last) {
    return String(dhcp.net[0]) + "." + dhcp.net[1] + "." + dhcp.net[2] + "." + last;
}
static String macStr(const uint8_t m[6]) {
    char b[20];
    snprintf(b, sizeof(b), "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    return b;
}

static void dhcpLoadRes() {
    prefs.begin("cardkvm", true);
    size_t n = prefs.getBytesLength("dhcpres");
    dhcp.nres = 0;
    if (n && n % sizeof(DhcpReservation) == 0 && n <= sizeof(dhcp.res)) {
        prefs.getBytes("dhcpres", dhcp.res, n);
        dhcp.nres = n / sizeof(DhcpReservation);
    }
    piResDone = prefs.getBool("pires", false);
    prefs.end();
    dhcpResLoaded = true;
}

static void dhcpSaveRes() {
    prefs.begin("cardkvm", false);
    if (dhcp.nres) prefs.putBytes("dhcpres", dhcp.res, dhcp.nres * sizeof(DhcpReservation));
    else prefs.remove("dhcpres");
    prefs.putBool("pires", piResDone);
    prefs.end();
}

static void dhcpStop() {
    if (dhcpSock >= 0) { close(dhcpSock); dhcpSock = -1; }
}

static void dhcpStart() {
    dhcpStop();
    if (!dhcpResLoaded) dhcpLoadRes();
    IPAddress me = WiFi.softAPIP();
    dhcp.net[0] = me[0]; dhcp.net[1] = me[1]; dhcp.net[2] = me[2]; dhcp.self = me[3];
    esp_netif_t *nf = apNetif();
    if (nf) esp_netif_dhcps_stop(nf);
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s >= 0) {
        int one = 1;
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        struct sockaddr_in a = {};
        a.sin_family = AF_INET;
        a.sin_port = htons(67);
        // bound to the hotspot IP: broadcast replies always leave through the hotspot
        // (lwIP still delivers everything sent to 255.255.255.255)
        a.sin_addr.s_addr = (uint32_t)me;
        if (bind(s, (struct sockaddr *)&a, sizeof(a)) == 0) {
            fcntl(s, F_SETFL, O_NONBLOCK);
            dhcpSock = s;
            return;
        }
        close(s);
    }
    if (nf) esp_netif_dhcps_start(nf);   // just in case: better the built-in server than none
}

// the paired Pi always keeps the same IP (before, after a Cardputer restart, the order in which devices
// reconnected could give it another IP, and the Cardputer then rejected it)
static void dhcpReservePi() {
    if (piResDone || !pairedIp.length() || !netClient.connected()) return;
    IPAddress ip;
    if (!ip.fromString(pairedIp) || netClient.remoteIP() != ip) return;
    if (ip[0] != dhcp.net[0] || ip[1] != dhcp.net[1] || ip[2] != dhcp.net[2]) return;
    const DhcpLease *l = dhcp.leaseByIp(ip[3], upSec());
    if (!l || !l->acked) return;
    if (const DhcpReservation *r = dhcp.resByMac(l->mac)) { if (r->ip == ip[3]) { piResDone = true; dhcpSaveRes(); } return; }
    if (dhcp.resByIp(ip[3])) return;    // that IP is reserved for another device: the user decides
    if (dhcp.reserve(l->mac, ip[3], "Pi (PiKVM)")) {
        piResDone = true;
        dhcpSaveRes();
        flash("Pi's IP reserved: " + pairedIp);
    }
}

static void dhcpLoop() {
    if (dhcpSock < 0) return;
    static uint8_t in[1024], out[600];
    for (int k = 0; k < 4; k++) {
        int n = recv(dhcpSock, in, sizeof(in), 0);
        if (n <= 0) break;
        int r = dhcp.handle(in, n, out, sizeof(out), upSec());
        if (r > 0) {
            struct sockaddr_in b = {};
            b.sin_family = AF_INET;
            b.sin_port = htons(68);
            b.sin_addr.s_addr = htonl(INADDR_BROADCAST);
            sendto(dhcpSock, out, r, 0, (struct sockaddr *)&b, sizeof(b));
        }
    }
    if (millis() - dhcpCheckMs > 3000) {
        dhcpCheckMs = millis();
        esp_netif_dhcp_status_t st;
        esp_netif_t *nf = apNetif();   // the built-in one must not come back on its own
        if (nf && esp_netif_dhcps_get_status(nf, &st) == ESP_OK && st == ESP_NETIF_DHCP_STARTED) esp_netif_dhcps_stop(nf);
        dhcpReservePi();
    }
}

static void deauth(const uint8_t mac[6]) {
    uint16_t aid = 0;
    if (esp_wifi_ap_get_sta_aid(mac, &aid) == ESP_OK && aid) esp_wifi_deauth_sta(aid);
}


// ---------------------------------------------------------------------------
// Joining an existing WiFi network: temporary, a restart goes back to the hotspot.
// The Cardputer tries the network with the hotspot still on. If it works it hands network and password
// to the Pi (which keeps them in memory only, until it restarts), waits for its confirmation and turns
// the hotspot off. The Pi then reconnects from the new network, presenting a key.
// ---------------------------------------------------------------------------
enum { J_IDLE, J_JOINING, J_PI, J_OFF_WAIT, J_FAIL };
static int joinSt = J_IDLE;
static String joinSsid, joinPass, joinMsg, joinIp;
static uint32_t joinT0 = 0, joinT1 = 0;
static bool piCredSent = false;
static int piWifiAck = 0;            // 1 = the Pi has the network, -1 = it cannot
static String linkKey;               // key the Pi presents from the new network
static bool piViaKey = false;        // the Pi is connected from the new network
static bool piHasHome = false;       // the Pi got the home network (tell it when going back to the hotspot)
static bool piMustMove = false;      // before the hotspot goes off the Pi must reconnect from the home network
static uint32_t piSeenMs = 0;        // last time the Pi was connected (from the hotspot)
static volatile uint8_t staFailReason = 0;
static bool scanBusy = false;
static bool scanForMenu = false;
struct ScanItem { String ssid; int rssi; bool open; };
static std::vector<ScanItem> scanList;
static bool netInLine = false;       // from the Pi: a text line between two commands
static WiFiClient pendClient;        // connection on probation: it must present the key
static uint32_t pendMs = 0;
static String pendLine;

static String jsonStr(const String &v) {
    String o = "\"";
    for (size_t i = 0; i < v.length(); i++) {
        char c = v[i];
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((uint8_t)c < 32) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
        else o += c;
    }
    return o + "\"";
}

static String hexOf(const String &v) {
    String o;
    char b[3];
    for (size_t i = 0; i < v.length(); i++) { snprintf(b, sizeof(b), "%02x", (uint8_t)v[i]); o += b; }
    return o;
}

static String savedSsid(String *pass = nullptr) {
    prefs.begin("cardkvm", true);
    String ss = prefs.getString("ssid", "");
    if (pass) *pass = prefs.getString("pass", "");
    prefs.end();
    return ss;
}

static const char *netMode() {
    bool sta = staConnected();
    return apUp ? (sta ? "both" : "ap") : (sta ? "sta" : "off");
}

static String wifiJson() {
    const char *st = joinSt == J_JOINING ? "joining" : joinSt == J_PI ? "pi" : joinSt == J_OFF_WAIT ? "ok" : joinSt == J_FAIL ? "fail" : "idle";
    String ssid = joinSt == J_IDLE && staConnected() ? WiFi.SSID() : joinSsid;
    String ip = joinIp.length() ? joinIp : (staConnected() ? WiFi.localIP().toString() : String(""));
    return "{\"t\":\"wifi\",\"mode\":\"" + String(netMode()) + "\",\"st\":\"" + st + "\",\"ssid\":" + jsonStr(ssid) +
           ",\"ip\":" + jsonStr(ip) + ",\"ap\":" + jsonStr(apSsid) + ",\"apip\":\"192.168.4.1\",\"msg\":" + jsonStr(joinMsg) +
           ",\"pi\":" + String(piViaKey || (netClient && netClient.connected()) ? 1 : 0) + "}";
}

static void wifiNotify() {
    String j = wifiJson();
    for (int i = 0; i < WEBSOCKETS_SERVER_CLIENT_MAX; i++)
        if (webAuth[i]) ws.sendTXT(i, j);
}

static void scanStart(bool forMenu) {
    if (scanBusy) return;
    if (apUp && !(WiFi.getMode() & WIFI_MODE_STA)) WiFi.mode(WIFI_AP_STA);   // scanning needs the station interface too
    scanForMenu = forMenu;
    scanBusy = WiFi.scanNetworks(true, false) == WIFI_SCAN_RUNNING;
    if (!scanBusy) scanList.clear();
}

static void scanLoop() {
    if (!scanBusy) return;
    int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return;
    scanBusy = false;
    scanList.clear();
    for (int i = 0; i < n; i++) {
        String ss = WiFi.SSID(i);
        if (!ss.length()) continue;
        bool dup = false;
        for (auto &x : scanList) if (x.ssid == ss) { dup = true; if (WiFi.RSSI(i) > x.rssi) x.rssi = WiFi.RSSI(i); break; }
        if (dup) continue;
        scanList.push_back({ss, WiFi.RSSI(i), WiFi.encryptionType(i) == WIFI_AUTH_OPEN});
    }
    WiFi.scanDelete();
    std::sort(scanList.begin(), scanList.end(), [](const ScanItem &a, const ScanItem &b) { return a.rssi > b.rssi; });
    if (apUp && joinSt != J_JOINING && !staConnected()) WiFi.mode(WIFI_AP);
    String saved = savedSsid();
    String j = "{\"t\":\"scan\",\"list\":[";
    for (size_t i = 0; i < scanList.size() && i < 20; i++) {
        if (i) j += ",";
        j += "{\"s\":" + jsonStr(scanList[i].ssid) + ",\"r\":" + String(scanList[i].rssi) + ",\"o\":" + String(scanList[i].open ? 1 : 0) +
             ",\"k\":" + String(scanList[i].ssid == saved ? 1 : 0) + "}";
    }
    j += "]}";
    for (int i = 0; i < WEBSOCKETS_SERVER_CLIENT_MAX; i++)
        if (webAuth[i]) ws.sendTXT(i, j);
}

static void wifiJoinStart(const String &ssid, String pass) {
    if (joinSt == J_JOINING || joinSt == J_PI || joinSt == J_OFF_WAIT || !apUp || !ssid.length()) return;
    String sp;
    if (!pass.length() && savedSsid(&sp) == ssid) pass = sp;   // password saved last time
    joinSsid = ssid; joinPass = pass; joinMsg = ""; joinIp = "";
    piCredSent = false; piWifiAck = 0; piMustMove = false;
    if (scanBusy) { WiFi.scanDelete(); scanBusy = false; }
    WiFi.mode(WIFI_AP_STA);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    WiFi.setHostname("cardkvm");
    staFailReason = 0;
    WiFi.begin(ssid.c_str(), pass.length() ? pass.c_str() : nullptr);
    joinSt = J_JOINING;
    joinT0 = millis();
    wifiNotify();
}

static void hotspotOff() {
    dropWebClients(true);
    dhcpStop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_STA);
    apUp = false;
}

// back to the hotspot (the Pi, if it moved to the home network, comes back too)
static void wifiBackToAP() {
    if (piHasHome && netClient && netClient.connected()) {
        netClient.print("CARDKVM-WIFI-OFF\n");
        uint32_t t = millis();
        while (millis() - t < 300) { delay(10); }
    }
    MDNS.end();
    linkKey = "";
    piViaKey = false;
    piHasHome = false;
    piMustMove = false;
    joinSt = J_IDLE;
    joinMsg = "";
    joinIp = "";
    dropWebClients(false);
    WiFi.disconnect(false);
    startAP();
    wifiNotify();
}

static bool piExpected() {   // a Pi is connected over WiFi (or was a moment ago: the channel change drops it)
    return (netClient && netClient.connected()) || (piSeenMs && millis() - piSeenMs < 60000);
}

static void wifiLoop() {
    scanLoop();
    if (netClient && netClient.connected() && !piViaKey) piSeenMs = millis();
    switch (joinSt) {
        case J_JOINING: {
            if (WiFi.status() == WL_CONNECTED && (uint32_t)WiFi.localIP() != 0) {
                joinIp = WiFi.localIP().toString();
                curSsid = joinSsid;
                prefs.begin("cardkvm", false);
                prefs.putString("ssid", joinSsid);
                prefs.putString("pass", joinPass);
                prefs.end();
                MDNS.end();
                if (MDNS.begin("cardkvm")) MDNS.addService("http", "tcp", 80);
                char k[17];
                snprintf(k, sizeof(k), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
                linkKey = k;
                joinSt = piExpected() ? J_PI : J_OFF_WAIT;
                joinT1 = millis();
                wifiNotify();
                break;
            }
            uint8_t r = staFailReason;
            bool auth = r == 2 || r == 15 || r == 202 || r == 204;
            bool noap = r == 201;
            uint32_t el = millis() - joinT0;
            if ((auth && el > 7000) || (noap && el > 9000) || el > 25000) {
                joinMsg = auth ? "wrong password?" : noap ? "network not found" : "the network does not answer";
                WiFi.disconnect(false);
                WiFi.mode(WIFI_AP);
                joinSt = J_FAIL;
                wifiNotify();
            }
            break;
        }
        case J_PI:
            // network and password to the Pi, between two commands (lines are told apart by their first byte)
            if (!piCredSent && netClient && netClient.connected() && !piViaKey && netPk.idx == 0 && !netInLine) {
                netClient.print("CARDKVM-WIFI " + hexOf(joinSsid) + " " + hexOf(joinPass) + " " + joinIp + " " + linkKey + "\n");
                piCredSent = true;
                joinT1 = millis();
            }
            if (piWifiAck == 1) {
                piHasHome = true;
                piMustMove = true;
                joinSt = J_OFF_WAIT;
                joinT1 = millis();
                wifiNotify();
            } else if (piWifiAck == -1 || millis() - joinT1 > (piCredSent ? 20000UL : 45000UL)) {
                // no answer: the Pi (dropped for a moment by the hotspot's channel change)
                // has 45 s to reconnect and 20 s to confirm
                // the Pi stays on the hotspot: keep it on, together with the home network
                joinMsg = piWifiAck == -1 ? "the Pi cannot switch network: hotspot left on"
                                          : "the Pi did not answer: hotspot left on";
                joinSt = J_IDLE;
                wifiNotify();
            }
            break;
        case J_OFF_WAIT:
            // a few seconds so the page gets the new address, then the hotspot goes off
            if (millis() - joinT1 > 10000 && (!piMustMove || piViaKey)) {
                hotspotOff();
                joinSt = J_IDLE;
                joinMsg = "";
                piMustMove = false;
            } else if (piMustMove && !piViaKey && millis() - joinT1 > 45000) {
                // the Pi does not show up from the home network (out of range?): it stays on the hotspot, which stays on
                joinMsg = "the Pi cannot reach that network: hotspot left on";
                joinSt = J_IDLE;
                piMustMove = false;
                wifiNotify();
            }
            break;
    }
    // connection on probation from the new network: it must send the key within 3 seconds
    if (pendClient) {
        while (pendClient.available()) {
            int b = pendClient.read();
            if (b == '\n') {
                if (linkKey.length() && pendLine == "CARDKVM-KEY " + linkKey) {
                    if (netClient) netClient.stop();
                    netClient = pendClient;
                    netClient.setNoDelay(true);
                    netPk.idx = 0;
                    netInLine = false;
                    netLine = "";
                    piViaKey = true;
                    flash("Pi connected from " + netClient.remoteIP().toString());
                    pendClient = WiFiClient();
                } else {
                    pendClient.stop();
                }
                pendLine = "";
                break;
            }
            if (pendLine.length() < 64) pendLine += (char)b;
        }
        if (pendClient && millis() - pendMs > 3000) pendClient.stop();
    }
}

static void wifiCmd(uint8_t num, const String &m) {
    if (m == "WIFI?") { String j = wifiJson(); ws.sendTXT(num, j); }
    else if (m == "WIFI-SCAN") scanStart(false);
    else if (m == "WIFI-AP") { if (!apUp || staConnected()) wifiBackToAP(); }
    else if (m.startsWith("WIFI-JOIN\n")) {
        int a = m.indexOf('\n', 10);
        if (a < 0) return;
        wifiJoinStart(m.substring(10, a), m.substring(a + 1));
    }
}

// text lines from the Pi (between PiKVM commands)
static void netTextLine(const String &l) {
    if (l.startsWith("CARDKVM-VIDEO ")) {
        int sp = l.indexOf(' ', 14);
        piVideoTok = sp > 0 ? l.substring(14, sp) : l.substring(14);
        piVideoPort = sp > 0 ? l.substring(sp + 1) : String("8099");
        piVideoTok.trim();
        piVideoPort.trim();
    } else if (l == "CARDKVM-WIFI-OK") {
        piWifiAck = 1;
    } else if (l.startsWith("CARDKVM-WIFI-FAIL")) {
        piWifiAck = -1;
    }
}

static void acceptClients() {
    WiFiClient c = server.available();
    if (!c) return;
    String ip = c.remoteIP().toString();
    if (pairedIp.length() && ip != pairedIp) {
        // from the home network the Pi has another IP: accepted only if it presents the key
        if (linkKey.length() && !pendClient) {
            pendClient = c;
            pendMs = millis();
            pendLine = "";
            return;
        }
        rejectedIp = ip;
        rejectedMs = millis();
        c.stop();
        return;
    }
    if (!pairedIp.length()) {
        pairedIp = ip;
        prefs.begin("cardkvm", false);
        prefs.putString("piip", pairedIp);
        prefs.end();
        flash("Paired with Pi " + ip);
    }
    if (netClient) netClient.stop();  // the Pi reconnected: the new connection wins
    netClient = c;
    netClient.setNoDelay(true);
    netPk.idx = 0;
    netInLine = false;
    netLine = "";
    piViaKey = false;
}

static void sendLocalKeys(const Keyboard_Class::KeysState &st) {
    uint8_t r[8] = {st.modifiers, 0};
    int n = 0;
    for (uint8_t k : st.hid_keys)
        if (k && n < 6) r[2 + n++] = k;
    route(HID_KBD, r);
}

static void pumpNet() {
    uint8_t resp[8];
    if (!serversUp) return;
    acceptClients();
    if (!netClient) return;
    if (!netClient.connected()) {
        netClient.stop();
        return;
    }
    while (netClient.available()) {
        int b = netClient.read();
        if (b < 0) break;
        // PiKVM commands always start with 0x33; a text line from the Pi starts with 'C'
        if (netInLine || (netPk.idx == 0 && b == 'C')) {
            netInLine = true;
            if (b == '\n') {
                netInLine = false;
                netTextLine(netLine);
                netLine = "";
            } else if (netLine.length() < 96) {
                netLine += (char)b;
            }
            continue;
        }
        if (kvmFeed(kvm, netPk, (uint8_t)b, millis(), resp)) {
            netClient.write(resp, 8);
            lastNetMs = millis();
        }
    }
    if (kvmTimeout(kvm, netPk, millis(), resp)) netClient.write(resp, 8);
}

// everything that must always run, menus included
static void serviceAll() {
    kvm.usbOnline = outBt ? bleHidConnected() : (hidUsbMounted() && !hidUsbSuspended());
    kvm.leds      = outBt ? bleLeds() : hidUsbLeds();
    pumpNet();
    webLoop();
    dhcpLoop();
    wifiLoop();
    screenTick();
    batteryTick();
    uint32_t us = micros();
    if (us - lastSmoothUs >= 1000) {   // smooth mouse: one step per millisecond
        lastSmoothUs = us;
        smTick(kvm, smooth);
    }
    bleTick();
    hidUsbPoll();
}

// ---------------------------------------------------------------------------
// Screens
// ---------------------------------------------------------------------------
static String webUrl() { return "http://" + (apUp ? String("192.168.4.1") : WiFi.localIP().toString()); }

static String rightTag() {
    String t = kvm.mouseMode == KVM_MOUSE_REL ? "rel" : "abs";
    if (kvm.leds & 2) t = "CAPS " + t;
    if (batPct >= 0) t += "  " + String(batPct) + "%";
    return t;
}

static String g_sig;   // what is on screen: redraw only on change (a redraw blocks the loop for ~15 ms)
static void statusRow(int y, uint16_t dot, const String &label, const String &value) {
    g_sig += label + value + String(dot) + "|";
    canvas.fillCircle(11, y + 8, 4, dot);
    canvas.setTextColor(COL_DIM, COL_BG);
    canvas.drawString(label, 22, y);
    canvas.setTextColor(COL_TEXT, COL_BG);
    canvas.drawString(fit(value, canvas.width() - 82), 76, y);
}

static void drawHome(bool force = false) {
    static String lastSig;
    if (scrState == 2 && !force) return;     // screen off: nothing to draw (redrawn on wake-up)
    uint32_t now = millis();
    g_sig = rightTag();
    header("Cardputer-KVM", g_sig);
    int y = 25;
    // PC
    if (outBt) {
        if (bleHidConnected()) statusRow(y, COL_OK, "PC", "Bluetooth connected");
        else statusRow(y, COL_WARN, "PC", "Bluetooth: pair it");
    }
    else if (!hidUsbMounted()) statusRow(y, COL_WARN, "PC", "not connected");
    else if (hidUsbSuspended()) statusRow(y, COL_WARN, "PC", "suspended");
    else statusRow(y, COL_OK, "PC", "connected");
    y += 19;
    // PiKVM
    bool netAlive = netClient && netClient.connected();
    if (netAlive && now - lastNetMs < 3000) statusRow(y, COL_OK, "PiKVM", "WiFi active");
    else if (netAlive) statusRow(y, COL_WARN, "PiKVM", "connected, waiting");
    else statusRow(y, COL_DIM, "PiKVM", pairedIp.length() ? "waiting for " + pairedIp : "none");
    y += 19;
    // Web / phone
    if (remoteClients() && now - lastWebMs < 3000) statusRow(y, COL_OK, "Web", "in use");
    else if (remoteClients()) statusRow(y, COL_OK, "Web", "connected");
    else if (serversUp) statusRow(y, COL_ACCENT, "Web", "PIN " + webPin);
    else statusRow(y, COL_DIM, "Web", "off (no WiFi)");
    y += 19;
    // Network
    if (apUp) statusRow(y, COL_OK, "Network", apSsid);
    else if (staUp()) statusRow(y, COL_OK, "Network", curSsid);
    else statusRow(y, COL_ERR, "Network", "not connected");
    y += 19;
    // messages
    bool fl = flashMsg.length() && now - flashMs < 3000, rj = rejectedIp.length() && now - rejectedMs < 10000;
    g_sig += String(fl) + flashMsg + String(rj) + rejectedIp;
    if (!force && g_sig == lastSig) return;
    lastSig = g_sig;
    if (fl) {
        canvas.setTextColor(COL_ACCENT, COL_BG);
        canvas.drawString(fit(flashMsg, canvas.width() - 12), 6, y);
    } else if (rj) {
        canvas.setTextColor(COL_ERR, COL_BG);
        canvas.drawString("Rejected " + rejectedIp, 6, y);
    }
    footer("Enter menu   opt local keyboard");
    canvas.pushSprite(0, 0);
}

// info screen: redraws every half second, ` goes back
// keyFn gets the keys: return true to leave
static void infoScreen(void (*drawFn)(), bool (*keyFn)(const Input &)) {
    uint32_t last = 0;
    while (true) {
        if (millis() - last > 500) { drawFn(); last = millis(); }
        Input in = readInput();
        if (!in.any) { delay(5); continue; }
        menuKeys(in);
        if (in.back) return;
        if (keyFn && keyFn(in)) return;
        last = 0;
    }
}

static void newPinAndKick() {
    newWebPin(true);
    for (int i = 0; i < WEBSOCKETS_SERVER_CLIENT_MAX; i++)
        if (webAuth[i]) { webAuth[i] = false; ws.disconnect(i); }
    kvmReleaseAll(kvm);
}

static void drawWeb() {
    header("Web page", remoteClients() ? String(remoteClients()) + " connected" : "");
    if (!serversUp) {
        canvas.drawString("WiFi off: choose a network", 6, 30);
        canvas.drawString("from Menu > Network", 6, 50);
    } else {
        canvas.setTextColor(COL_ACCENT, COL_BG);
        canvas.setTextDatum(top_center);
        canvas.drawString(webUrl(), canvas.width() / 2, 25);
        canvas.setTextColor(COL_DIM, COL_BG);
        canvas.drawString("PIN", canvas.width() / 2, 45);
        canvas.setFont(&fonts::Font7);
        canvas.setTextColor(COL_TEXT, COL_BG);
        canvas.drawString(webPin, canvas.width() / 2, 63);
        canvas.setFont(&fonts::Font2);
        canvas.setTextDatum(top_left);
    }
    footer("N new PIN   ` back");
    canvas.pushSprite(0, 0);
}
static bool keysWeb(const Input &in) {
    for (char c : in.text)
        if (c == 'n' || c == 'N') { newPinAndKick(); flash("New web PIN: " + webPin); }
    return false;
}

// ---------------------------------------------------------------------------
// Hotspot: connected devices, DHCP reservations, slots
// ---------------------------------------------------------------------------
struct DevRow {
    uint8_t mac[6];
    int rssi;
    uint8_t ip;        // 0 = unknown
    String name;
    String tags;
    bool reserved;
};

static std::vector<DevRow> listDevices() {
    std::vector<DevRow> v;
    wifi_sta_list_t sl;
    if (esp_wifi_ap_get_sta_list(&sl) != ESP_OK) return v;
    for (int i = 0; i < sl.num; i++) {
        DevRow d;
        memcpy(d.mac, sl.sta[i].mac, 6);
        d.rssi = sl.sta[i].rssi;
        const DhcpLease *l = dhcp.lastLease(d.mac);
        const DhcpReservation *r = dhcp.resByMac(d.mac);
        d.ip = l ? l->ip : (r ? r->ip : 0);
        d.name = (l && l->name[0]) ? String(l->name) : (r ? String(r->name) : String(""));
        d.reserved = r != nullptr;
        if (d.ip) {
            String ip = ipStr(d.ip);
            if (pairedIp == ip) d.tags += netClient.connected() ? " [Pi]" : " [Pi?]";
            for (int k = 0; k < WEBSOCKETS_SERVER_CLIENT_MAX; k++)
                if (webAuth[k] && ws.remoteIP(k).toString() == ip) { d.tags += " [page]"; break; }
        }
        v.push_back(d);
    }
    return v;
}

static String devLabel(const DevRow &d) {
    String who = d.name.length() ? d.name : macStr(d.mac).substring(9);
    return (d.ip ? "." + String(d.ip) : String("?")) + " " + who + d.tags + (d.reserved ? " R" : "") + " " + String(d.rssi);
}

// "50" or "192.168.4.50" -> 50 (0 if invalid)
static uint8_t askIp(const String &title, uint8_t cur) {
    String v = cur ? String(cur) : String("");
    if (!textInput(title, "IP: last number (2-254)", v, false)) return 0;
    int dot = v.lastIndexOf('.');
    if (dot >= 0) v = v.substring(dot + 1);
    int n = v.toInt();
    if (n < 2 || n > 254 || n == dhcp.self) {
        message("Reservation", "Invalid IP:", v, COL_ERR);
        delay(1500);
        return 0;
    }
    return (uint8_t)n;
}

// reserve mac -> ip; whoever had that IP is disconnected (it reconnects and gets another one)
static void applyReservation(const uint8_t mac[6], uint8_t ip, const String &name, uint8_t curIp, bool connected) {
    uint8_t other[6];
    bool kickOther = false;
    if (const DhcpLease *o = dhcp.leaseByIp(ip, upSec()))
        if (memcmp(o->mac, mac, 6) != 0) { memcpy(other, o->mac, 6); kickOther = true; }
    if (!dhcp.reserve(mac, ip, name.c_str())) {
        message("Reservation", "No slots left (max 8)", "remove one first", COL_ERR);
        delay(1800);
        return;
    }
    // the paired Pi changes IP: the Cardputer must accept it at the new one
    if (curIp && pairedIp == ipStr(curIp) && ip != curIp) {
        pairedIp = ipStr(ip);
        prefs.begin("cardkvm", false);
        prefs.putString("piip", pairedIp);
        prefs.end();
    }
    if (pairedIp == ipStr(ip)) piResDone = true;
    dhcpSaveRes();
    if (kickOther) deauth(other);
    if (connected && curIp != ip) {
        std::vector<String> yn = {"Yes, reconnect it now", "No, at its next renewal"};
        if (menu("New IP ." + String(ip), yn, "it reconnects by itself") == 0) deauth(mac);
    }
    message("Reservation", "Reserved " + ipStr(ip), name, COL_OK);
    delay(1000);
}

static void deviceMenu(const DevRow &d) {
    while (true) {
        std::vector<String> items;
        std::vector<int> acts;
        items.push_back("MAC " + macStr(d.mac));                          acts.push_back(0);
        if (d.ip) { items.push_back("Reserve this IP (." + String(d.ip) + ")"); acts.push_back(1); }
        items.push_back("Reserve another IP...");                        acts.push_back(2);
        if (dhcp.resByMac(d.mac)) { items.push_back("Remove reservation");     acts.push_back(3); }
        items.push_back("Disconnect (it may reconnect)");                  acts.push_back(4);
        int c = menu(d.name.length() ? d.name : (d.ip ? ipStr(d.ip) : String("Device")), items);
        if (c < 0) return;
        switch (acts[c]) {
            case 0: break;
            case 1: applyReservation(d.mac, d.ip, d.name, d.ip, true); return;
            case 2: {
                const DhcpReservation *r = dhcp.resByMac(d.mac);
                uint8_t ip = askIp("Reserve IP", r ? r->ip : d.ip);
                if (ip) { applyReservation(d.mac, ip, d.name, d.ip, true); return; }
                break;
            }
            case 3:
                dhcp.unreserve(d.mac);
                dhcpSaveRes();
                message("Reservation", "Reservation removed", "", COL_OK);
                delay(900);
                return;
            case 4:
                deauth(d.mac);
                return;
        }
    }
}

static void devicesMenu() {
    int last = 0;
    while (true) {
        std::vector<DevRow> v = listDevices();
        if (v.empty()) {
            message("Devices", "No devices", "on the hotspot");
            delay(1500);
            return;
        }
        std::vector<String> items;
        for (auto &d : v) items.push_back(devLabel(d));
        int c = menu("Connected " + String(v.size()) + "/" + String(apMax), items, "R = reserved IP   Enter options", last);
        if (c < 0) return;
        last = c;
        deviceMenu(v[c]);
    }
}

static bool parseMac(String t, uint8_t m[6]) {
    t.replace(":", ""); t.replace("-", ""); t.replace(".", ""); t.replace(" ", "");
    if (t.length() != 12) return false;
    for (int i = 0; i < 6; i++) {
        char *end;
        String b = t.substring(i * 2, i * 2 + 2);
        long x = strtol(b.c_str(), &end, 16);
        if (*end) return false;
        m[i] = (uint8_t)x;
    }
    return true;
}

static void reservationsMenu() {
    int last = 0;
    while (true) {
        std::vector<String> items;
        for (int i = 0; i < dhcp.nres; i++) {
            const DhcpReservation &r = dhcp.res[i];
            items.push_back("." + String(r.ip) + " " + (r.name[0] ? String(r.name) : macStr(r.mac).substring(9)));
        }
        items.push_back("[Add by hand...]");
        int c = menu("DHCP reservations " + String(dhcp.nres) + "/" + String(DhcpCore::MAX_RES), items, "Enter options   ` back", last);
        if (c < 0) return;
        last = c;
        if (c == dhcp.nres) {
            String ms;
            uint8_t mac[6];
            if (!textInput("New reservation", "MAC (e.g. aa:bb:cc:dd:ee:ff)", ms, false)) continue;
            if (!parseMac(ms, mac)) { message("Reservation", "Invalid MAC", ms, COL_ERR); delay(1500); continue; }
            uint8_t ip = askIp("New reservation", 0);
            if (!ip) continue;
            String name;
            textInput("New reservation", "Name (optional)", name);
            uint8_t cur = 0;
            if (const DhcpLease *l = dhcp.leaseByMac(mac, upSec())) cur = l->ip;
            applyReservation(mac, ip, name, cur, cur != 0);
            continue;
        }
        DhcpReservation r = dhcp.res[c];
        std::vector<String> opts = {"MAC " + macStr(r.mac), "Change IP...", "Remove reservation"};
        int k = menu("." + String(r.ip) + " " + String(r.name), opts);
        if (k == 1) {
            uint8_t ip = askIp("Change IP", r.ip);
            uint8_t cur = 0;
            if (const DhcpLease *l = dhcp.leaseByMac(r.mac, upSec())) cur = l->ip;
            if (ip) applyReservation(r.mac, ip, String(r.name), cur, cur != 0);
        } else if (k == 2) {
            dhcp.unreserve(r.mac);
            dhcpSaveRes();
        }
    }
}

static void slotsMenu() {
    std::vector<String> v;
    for (int i = 1; i <= 8; i++) v.push_back(String(i) + (i == 1 ? " device" : " devices") + (i == apMax ? "  (now)" : ""));
    int k = menu("Hotspot slots", v, "devices at the same time", apMax - 1);
    if (k < 0 || k + 1 == apMax) return;
    apMax = k + 1;
    prefs.begin("cardkvm", false);
    prefs.putUChar("apmax", apMax);
    prefs.end();
    message("Hotspot", "Restarting the hotspot...", "devices will reconnect");
    startAP();
}

// joining an existing WiFi from the Cardputer: scan, choose, password, progress
static void joinFromMenu() {
    if (!apUp) wifiBackToAP();
    scanStart(true);
    while (scanBusy) {
        message("WiFi network", "Scanning...", "` cancel");
        if (readInput().back) return;
        delay(60);
    }
    String sp, saved = savedSsid(&sp);
    std::vector<String> items;
    for (auto &x : scanList)
        items.push_back(x.ssid + "  " + String(x.rssi) + (x.open ? " (open)" : "") + (x.ssid == saved ? " *" : ""));
    items.push_back("[Type network name]");
    int idx = menu("Existing WiFi", items, "* = saved password   ` back");
    if (idx < 0) return;
    String ssid, pass;
    bool needPass = true;
    if (idx == (int)items.size() - 1) {
        if (!textInput("Hidden network", "Network name (SSID):", ssid, false)) return;
    } else {
        ssid = scanList[idx].ssid;
        needPass = !scanList[idx].open;
    }
    if (needPass) {
        if (ssid == saved) pass = sp;
        if (!textInput("WiFi password", ssid, pass)) return;
    }
    wifiJoinStart(ssid, pass);
    String last;
    while (joinSt == J_JOINING || joinSt == J_PI || joinSt == J_OFF_WAIT) {
        String l1 = joinSt == J_JOINING ? "Connecting to " + ssid + "..." :
                    joinSt == J_PI ? "Handing the network to the Pi..." : "Done: hotspot going off";
        String l2 = joinIp.length() ? "IP " + joinIp : "` keeps going in background";
        if (l1 + l2 != last) { message("WiFi network", l1, l2); last = l1 + l2; }
        if (readInput().back) return;
        delay(30);
    }
    if (joinSt == J_FAIL) message("WiFi network", "Not connected:", joinMsg, COL_ERR);
    else if (joinMsg.length()) message("WiFi network", "Connected " + joinIp, joinMsg, COL_WARN);
    else message("WiFi network", "Connected to " + ssid, "IP " + WiFi.localIP().toString() + "  (cardkvm.local)", COL_OK);
    waitKey();
}

static void hotspotMenu() {
    int last = 0;
    while (true) {
        std::vector<String> items = {
            "Join an existing WiFi...",
            "Connected devices (" + String(WiFi.softAPgetStationNum()) + ")",
            "DHCP reservations (" + String(dhcp.nres) + ")",
            "Slots: " + String(apMax) + " devices",
        };
        if (staConnected()) items[0] = "Leave " + WiFi.SSID() + " (hotspot only)";
        int c = menu("Hotspot", items, ";. move  Enter ok  ` back", last);
        if (c < 0) return;
        last = c;
        if (c == 0) { if (staConnected()) wifiBackToAP(); else joinFromMenu(); return; }
        else if (c == 1) devicesMenu();
        else if (c == 2) reservationsMenu();
        else slotsMenu();
    }
}

static void networkMenu(bool) {
    if (apUp) { hotspotMenu(); return; }
    std::vector<String> items = {"Back to the hotspot", "Join another WiFi..."};
    int c = menu("Network", items, "a restart brings the hotspot back");
    if (c == 0) { message("WiFi network", "Back to the hotspot...", apSsid); wifiBackToAP(); }
    else if (c == 1) joinFromMenu();
}

static void drawNet() {
    header("Network");
    int y = 26;
    canvas.setTextColor(COL_DIM, COL_BG);
    if (apUp) {
        canvas.drawString(staConnected() ? "Hotspot + " + fit(WiFi.SSID(), 90) + " " + WiFi.localIP().toString() : String("Cardputer's hotspot"), 6, y); y += 20;
        canvas.setTextColor(COL_TEXT, COL_BG);
        canvas.drawString("Name  " + apSsid, 6, y); y += 18;
        canvas.drawString("Pass  " + apPass, 6, y); y += 18;
        canvas.drawString("IP    192.168.4.1", 6, y);
        canvas.setTextColor(COL_DIM, COL_BG);
        canvas.drawRightString("connected " + String(WiFi.softAPgetStationNum()) + "/" + String(apMax), canvas.width() - 6, y);
    } else if (staUp()) {
        canvas.drawString("Existing WiFi (restart: hotspot)", 6, y); y += 20;
        canvas.setTextColor(COL_TEXT, COL_BG);
        canvas.drawString("Name  " + curSsid, 6, y); y += 18;
        canvas.drawString("IP    " + WiFi.localIP().toString(), 6, y); y += 18;
        canvas.drawString("Signal " + String(WiFi.RSSI()) + " dBm   cardkvm.local", 6, y);
    } else {
        canvas.setTextColor(COL_ERR, COL_BG);
        canvas.drawString("Not connected", 6, y);
    }
    if (btName.length()) {
        canvas.setTextColor(COL_DIM, COL_BG);
        String bt = "BT " + btName;
        if (outBt) bt += bleHidConnected() ? "  PC ok" : "  PC: pair it";
        canvas.drawString(fit(bt, canvas.width() - 12), 6, 98);
    }
    footer(apUp ? "Enter network & devices" : "Enter back to hotspot");
    canvas.pushSprite(0, 0);
}
static bool keysNet(const Input &in) {
    if (in.enter) { networkMenu(true); startServers(); }
    return false;
}

static void drawPikvm() {
    uint32_t now = millis();
    header("PiKVM", kvm.mouseMode == KVM_MOUSE_REL ? "mouse rel" : "mouse abs");
    int y = 26;
    bool netAlive = netClient && netClient.connected();
    canvas.setTextColor(COL_DIM, COL_BG); canvas.drawString("WiFi", 6, y);
    canvas.setTextColor(netAlive ? COL_OK : COL_TEXT, COL_BG);
    canvas.drawString(netAlive ? (now - lastNetMs < 3000 ? "active" : "connected") : "not connected", 60, y); y += 18;
    canvas.setTextColor(COL_DIM, COL_BG); canvas.drawString("Pi", 6, y);
    canvas.setTextColor(COL_TEXT, COL_BG);
    canvas.drawString(piViaKey && netAlive ? netClient.remoteIP().toString() + " (home WiFi)" :
                      pairedIp.length() ? pairedIp + ":" + String(NET_PORT) : "none paired", 60, y); y += 18;
    canvas.setTextColor(COL_DIM, COL_BG);
    canvas.drawString("Commands " + String(kvm.okCount) + "  errors " + String(kvm.errCount), 6, y);
    footer("P forget Pi   ` back");
    canvas.pushSprite(0, 0);
}
static bool keysPikvm(const Input &in) {
    for (char c : in.text)
        if (c == 'p' || c == 'P') {
            pairedIp = "";
            prefs.begin("cardkvm", false);
            prefs.remove("piip");
            prefs.putBool("pires", false);
            prefs.end();
            piResDone = false;
            if (netClient) netClient.stop();
            flash("Pairing cleared");
        }
    return false;
}

// all Cardputer keys go to the PC until opt is pressed
static void localKeyboard() {
    localKbd = true;
    const uint8_t none[8] = {0};
    route(HID_KBD, none);
    header("Local keyboard", "active");
    canvas.setTextDatum(top_center);
    canvas.setFont(&fonts::Font4);
    canvas.setTextColor(COL_ACCENT, COL_BG);
    canvas.drawString("Type on the PC", canvas.width() / 2, 40);
    canvas.setFont(&fonts::Font2);
    canvas.setTextColor(COL_DIM, COL_BG);
    canvas.drawString("every key goes to the PC", canvas.width() / 2, 74);
    canvas.setTextDatum(top_left);
    footer("opt to leave");
    canvas.pushSprite(0, 0);
    while (true) {
        serviceAll();
        M5Cardputer.update();
        if (M5Cardputer.Keyboard.isChange()) {
            if (M5Cardputer.Keyboard.isPressed()) {
                powerKey(false);
                Keyboard_Class::KeysState st = M5Cardputer.Keyboard.keysState();
                if (st.opt) break;
                sendLocalKeys(st);
            } else {
                route(HID_KBD, none);
            }
        }
        delay(1);
    }
    route(HID_KBD, none);
    localKbd = false;
    // wait for opt to be released
    while (M5Cardputer.Keyboard.isPressed()) { serviceAll(); M5Cardputer.update(); delay(1); }
}


// ---------------------------------------------------------------------------
// Preview of the PC screen. One connection to the Pi stays open (/pv): once a picture is drawn
// the Cardputer asks for the next one ("N zoom x y mouseX mouseY") and the Pi answers with a
// 240x135 JPEG of a few KB and the position of the mouse pointer found in the picture.
// The Pi only works when the screen changes; a separate task receives, so keyboard and mouse never
// stall. Keys: ; . , / pan  + - zoom  0 whole screen  m magnifier that follows the mouse
// opt type on the PC  ` leave
// ---------------------------------------------------------------------------
static const int PV_MAX = 24 * 1024;
static uint8_t pvBuf[PV_MAX];         // reserved at boot: the preview always has its memory
static volatile int pvLen = 0;           // >0: picture ready to draw (the task waits)
static volatile bool pvRun = false;
static volatile int pvErr = 0;           // 0 ok, 1 Pi unreachable, 2 odd answer, 3 video off
static volatile int pvCx = -1, pvCy = -1;   // pointer found by the Pi (0..10000), -1 = unknown
static char pvHost[40], pvTok[48];
static uint16_t pvPort = 8099;
static int pvZ = 1;
static float pvX = 0.5f, pvY = 0.5f;
static SemaphoreHandle_t pvMux = nullptr;
static StaticSemaphore_t pvMuxBuf;
static TaskHandle_t pvTaskH = nullptr;
static StackType_t pvStack[6144];
static StaticTask_t pvTcb;

// one line from the Pi (without \r\n); false if it does not arrive in time
static bool pvLine(WiFiClient &c, char *out, int max, uint32_t ms) {
    int n = 0;
    uint32_t t0 = millis();
    while (millis() - t0 < ms) {
        if (!c.available()) { if (!c.connected()) return false; vTaskDelay(1); continue; }
        char ch = c.read();
        if (ch == '\n') { while (n && out[n - 1] == '\r') n--; out[n] = 0; return true; }
        if (n < max - 1) out[n++] = ch;
    }
    return false;
}

static void pvTask(void *) {
    WiFiClient c;
    static char host[40], tok[48], line[96];
    while (true) {
        if (!pvRun) { if (c.connected()) c.stop(); vTaskDelay(pdMS_TO_TICKS(20)); continue; }
        if (!c.connected()) {
            xSemaphoreTake(pvMux, portMAX_DELAY);
            strcpy(host, pvHost); strcpy(tok, pvTok);
            uint16_t port = pvPort;
            xSemaphoreGive(pvMux);
            if (!host[0] || !c.connect(host, port, 1500)) { pvErr = 1; vTaskDelay(pdMS_TO_TICKS(500)); continue; }
            c.setNoDelay(true);
            c.printf("GET /pv?t=%s&w=%d&h=%d HTTP/1.0\r\nHost: %s\r\n\r\n", tok, (int)canvas.width(), (int)canvas.height(), host);
            bool ok = pvLine(c, line, sizeof(line), 3000) && strstr(line, " 200 ");
            if (ok) while (pvLine(c, line, sizeof(line), 2000) && line[0]) {}
            if (!ok) {
                pvErr = strstr(line, " 503 ") ? 3 : 2;
                c.stop();
                vTaskDelay(pdMS_TO_TICKS(800));
                continue;
            }
        }
        if (pvLen > 0) { vTaskDelay(1); continue; }      // the previous picture has not been drawn yet
        // the next one, with the current zoom and position (and the mouse, if the Cardputer knows where it is)
        bool absOk = lastAbsMs && millis() - lastAbsMs < 1000;
        xSemaphoreTake(pvMux, portMAX_DELAY);
        snprintf(line, sizeof(line), "N %d %.4f %.4f %d %d\n", pvZ, pvX, pvY, absOk ? (int)lastAbsX : -1, absOk ? (int)lastAbsY : -1);
        xSemaphoreGive(pvMux);
        c.print(line);
        if (!pvLine(c, line, sizeof(line), 4000)) { pvErr = 2; c.stop(); continue; }
        if (line[0] == 'W') { pvErr = 3; vTaskDelay(pdMS_TO_TICKS(300)); continue; }   // no video (yet)
        int len = 0, cx = -1, cy = -1;
        if (sscanf(line, "P %d %d %d", &len, &cx, &cy) != 3 || len <= 0 || len > PV_MAX) { pvErr = 2; c.stop(); continue; }
        int got = 0;
        uint32_t t0 = millis();
        while (got < len && millis() - t0 < 4000) {
            int n = c.read(pvBuf + got, len - got);
            if (n > 0) got += n;
            else { if (!c.connected() && !c.available()) break; vTaskDelay(1); }
        }
        if (got != len) { pvErr = 2; c.stop(); continue; }
        xSemaphoreTake(pvMux, portMAX_DELAY);
        pvCx = cx; pvCy = cy;
        pvLen = len;
        xSemaphoreGive(pvMux);
        pvErr = 0;
    }
}

static String pvHostNow() { return (netClient && netClient.connected()) ? netClient.remoteIP().toString() : pairedIp; }

// where to look (zoom and centre); the task uses it for the next picture
static void pvView(int z, float x, float y) {
    String host = pvHostNow();
    xSemaphoreTake(pvMux, portMAX_DELAY);
    snprintf(pvHost, sizeof(pvHost), "%s", host.c_str());
    snprintf(pvTok, sizeof(pvTok), "%s", piVideoTok.c_str());
    pvPort = piVideoPort.toInt() > 0 ? piVideoPort.toInt() : 8099;
    pvZ = z; pvX = x; pvY = y;
    xSemaphoreGive(pvMux);
}

static void waitKeysUp() {
    while (M5Cardputer.Keyboard.isPressed()) { serviceAll(); M5Cardputer.update(); delay(1); }
}

static void previewScreen() {
    if (!piVideoTok.length()) {
        message("Preview", "Needs the Pi connected", "over WiFi (Pi package)", COL_WARN);
        waitKey();
        return;
    }
    if (!pvMux) pvMux = xSemaphoreCreateMutexStatic(&pvMuxBuf);
    if (!pvTaskH) pvTaskH = xTaskCreateStaticPinnedToCore(pvTask, "preview", sizeof(pvStack), nullptr, 1, pvStack, &pvTcb, 0);
    int z = 1;
    float x = 0.5f, y = 0.5f;
    bool kbd = false, any = false, follow = false;
    keepScreenOn = true;
    uint32_t frames = 0, fpsT = millis(), hintT = millis(), waitT = 0, followT = 0;
    int fps = 0;
    const uint8_t none[8] = {0};
    auto clampXY = [&]() {
        float h = 0.5f / z;
        x = constrain(x, h, 1 - h);
        y = constrain(y, h, 1 - h);
    };
    xSemaphoreTake(pvMux, portMAX_DELAY);
    pvLen = 0;
    pvCx = pvCy = -1;
    xSemaphoreGive(pvMux);
    pvView(z, x, y);
    pvRun = true;
    waitKeysUp();
    bool dirty = false;
    while (true) {
        serviceAll();
        if (pvLen > 0) {
            canvas.drawJpg(pvBuf, pvLen, 0, 0);
            xSemaphoreTake(pvMux, portMAX_DELAY);
            pvLen = 0;
            xSemaphoreGive(pvMux);
            frames++;
            any = true;
            dirty = true;
        } else if (!any && millis() - waitT > 500) {
            waitT = millis();
            canvas.fillScreen(COL_BG);
            canvas.setTextDatum(middle_center);
            canvas.setTextColor(pvErr == 0 ? COL_DIM : COL_WARN, COL_BG);
            canvas.drawString(pvErr == 1 ? "Pi unreachable" : pvErr == 3 ? "PiKVM video is off" :
                              pvErr == 2 ? "Update the Pi (preview)" : "Preview...", canvas.width() / 2, canvas.height() / 2);
            canvas.setTextDatum(top_left);
            dirty = true;
        }
        if (millis() - fpsT >= 1000) {
            fps = frames; frames = 0; fpsT = millis();
            // the Pi changed address (network change): the next connection goes to the new one
            String h = pvHostNow();
            if (h.length() && (h != pvHost || piVideoTok != pvTok)) pvView(z, x, y);
        }
        // magnifier: the centre of the view chases the mouse pointer (stops at the edges). Exact position
        // when the Cardputer moves the mouse, otherwise the pointer the Pi finds in the picture
        if (follow && z > 1 && millis() - followT > 40) {
            followT = millis();
            bool absOk = lastAbsMs && millis() - lastAbsMs < 1000;
            int cx = pvCx, cy = pvCy;
            if (absOk || cx >= 0) {
                float tx = absOk ? lastAbsX / 32767.0f : cx / 10000.0f, ty = absOk ? lastAbsY / 32767.0f : cy / 10000.0f;
                float ox = x, oy = y;
                x += (tx - x) * 0.6f;
                y += (ty - y) * 0.6f;
                clampXY();
                if (fabsf(x - ox) > 0.002f || fabsf(y - oy) > 0.002f) pvView(z, x, y);
            }
        }
        if (dirty) {
            if (kbd) {
                canvas.drawRect(0, 0, canvas.width(), canvas.height(), COL_ACCENT);
                canvas.drawRect(1, 1, canvas.width() - 2, canvas.height() - 2, COL_ACCENT);
            }
            if (kbd || millis() - hintT < 3000) {
                int hy = canvas.height() - 11;
                canvas.fillRect(0, hy, canvas.width(), 11, kbd ? COL_ACCENT : COL_SEL_BG);
                canvas.setFont(&fonts::Font0);
                canvas.setTextColor(kbd ? COL_BG : COL_TEXT);
                canvas.drawString(kbd ? String("KEYS TO THE PC   opt = stop") + (follow ? "   FOLLOW" : "") :
                                  "x" + String(z) + (follow ? " FOLLOW " : " ") + String(fps) + "fps ;.,/ +- 0 m opt=PC `", 3, hy + 2);
                canvas.setFont(&fonts::Font2);
            }
            canvas.pushSprite(0, 0);
            dirty = false;
        }
        M5Cardputer.update();
        if (M5Cardputer.Keyboard.isChange()) {
            if (M5Cardputer.Keyboard.isPressed()) {
                Keyboard_Class::KeysState st = M5Cardputer.Keyboard.keysState();
                if (st.opt) {                       // opt: keys to the PC / back to the preview
                    kbd = !kbd;
                    localKbd = kbd;
                    route(HID_KBD, none);
                    hintT = millis();
                    dirty = true;
                    waitKeysUp();
                } else if (kbd) {
                    sendLocalKeys(st);
                } else {
                    bool moved = false;
                    for (char ch : st.word) {
                        float step = 0.25f / z;
                        if (ch == '`') {
                            pvRun = false;
                            keepScreenOn = false;
                            waitKeysUp();
                            return;
                        }
                        if (ch == ';') { y -= step; moved = true; follow = false; }
                        else if (ch == '.') { y += step; moved = true; follow = false; }
                        else if (ch == ',') { x -= step; moved = true; follow = false; }
                        else if (ch == '/') { x += step; moved = true; follow = false; }
                        else if (ch == 'm' || ch == 'M') follow = !follow;
                        else if ((ch == '=' || ch == '+') && z < 8) { z *= 2; moved = true; }
                        else if (ch == '-' && z > 1) { z /= 2; moved = true; }
                        else if (ch == '0') { z = 1; x = y = 0.5f; moved = true; }
                    }
                    if (moved) { clampXY(); pvView(z, x, y); }
                    hintT = millis();
                    dirty = true;
                }
            } else if (kbd) {
                route(HID_KBD, none);
            }
        }
        if (!kbd && millis() - hintT > 3000 && millis() - hintT < 3100) dirty = true;   // hide the hint
        delay(1);
    }
}

static String secText(uint16_t s) { return !s ? String("never") : s < 60 ? String(s) + " s" : String(s / 60) + " min"; }

static void savePower() {
    prefs.begin("cardkvm", false);
    prefs.putUShort("dimsec", dimSec);
    prefs.putUShort("offsec", offSec);
    prefs.putBool("pilowoff", piLowOff);
    prefs.end();
}

static void powerMenu() {
    static const uint16_t DIM[] = {15, 30, 60, 0};
    static const uint16_t OFF[] = {60, 120, 300, 600, 0};
    int last = 0;
    while (true) {
        std::vector<String> items = {
            "Dim screen after: " + secText(dimSec),
            "Screen off after: " + secText(offSec),
            String("Pi off at ") + PI_LOW_PCT + "% battery: " + (piLowOff ? "on" : "off"),
            "Battery: " + (batPct >= 0 ? String(batPct) + "%" : String("?")) + (piOffSent ? "  (Pi shut down)" : ""),
            "Cardputer-KVM " CARDKVM_VERSION,
            "Memory: " + String(ESP.getFreeHeap() / 1024) + " KB free, block " + String(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024) +
                " KB, min " + String(ESP.getMinFreeHeap() / 1024) + " KB",
        };
        int c = menu("Power", items, "Enter change  ` back", last);
        if (c < 0) return;
        last = c;
        if (c == 0) { int i = 0; while (DIM[i] != dimSec && DIM[i]) i++; dimSec = DIM[(i + 1) % 4]; }
        else if (c == 1) { int i = 0; while (OFF[i] != offSec && OFF[i]) i++; offSec = OFF[(i + 1) % 5]; }
        else if (c == 2) piLowOff = !piLowOff;
        else continue;
        savePower();
    }
}

static void mainMenu() {
    int last = 0;
    while (true) {
        std::vector<String> items = {
            "Web page  (PIN)",
            "Network",
            "PiKVM",
            "PC preview",
            "Local keyboard",
            String("Mouse PiKVM: ") + (kvm.mouseMode == KVM_MOUSE_REL ? "relative" : "absolute"),
            String("Output to the PC: ") + (outBt ? "Bluetooth" : "USB"),
            "Power",
            "Restart",
        };
        int c = menu("Menu", items, ";. move  Enter ok  ` back", last);
        if (c < 0) return;
        last = c;
        switch (c) {
            case 0: infoScreen(drawWeb, keysWeb); break;
            case 1: infoScreen(drawNet, keysNet); break;
            case 2: infoScreen(drawPikvm, keysPikvm); break;
            case 3: previewScreen(); break;
            case 4: localKeyboard(); break;
            case 5: kvm.mouseMode = kvm.mouseMode == KVM_MOUSE_REL ? KVM_MOUSE_ABS : KVM_MOUSE_REL; break;
            case 6: {
                bool nOut = !outBt;
                String what = String("Output: ") + (nOut ? "Bluetooth" : "USB");
                std::vector<String> ok = {"Yes, restart now", "Cancel"};
                if (menu(what + "?", ok, "needs a restart") != 0) break;
                prefs.begin("cardkvm", false);
                prefs.putBool("outbt", nOut);
                prefs.end();
                message("Restarting", what);
                delay(600);
                ESP.restart();
                break;
            }
            case 7: powerMenu(); break;
            case 8: ESP.restart(); break;
        }
    }
}

void setup() {
    kvm.sendKbd = outKbd;
    kvm.sendAbs = outAbs;
    kvm.sendRel = outRel;

    hidUsbBegin();
    USB.productName("Cardputer-KVM HID");
    USB.manufacturerName("M5Stack");
    USB.begin();

    auto cfg = M5.config();
    M5Cardputer.begin(cfg, true);
    M5Cardputer.Display.setRotation(1);
    M5Cardputer.Display.setBrightness(BRIGHT);
    canvas.setColorDepth(16);
    canvas.createSprite(M5Cardputer.Display.width(), M5Cardputer.Display.height());
    canvas.setFont(&fonts::Font2);
    canvas.setTextWrap(false);

    uiIdle = serviceAll;

    prefs.begin("cardkvm", true);
    pairedIp = prefs.getString("piip", "");
    webPin = prefs.getString("webpin", "");
    outBt = prefs.getBool("outbt", false);
    dimSec = prefs.getUShort("dimsec", 30);
    offSec = prefs.getUShort("offsec", 120);
    piLowOff = prefs.getBool("pilowoff", true);
    prefs.end();
    lastKeyMs = millis();
    if (webPin.length() != 6) newWebPin(true);
    // always start with the hotspot: the home WiFi is chosen each time (Menu > Network or from the page)
    WiFi.persistent(false);
    WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) { staFailReason = info.wifi_sta_disconnected.reason; },
                 ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    startAP();

    startServers();
    if (outBt) {
        uint8_t mac[6];
        esp_read_mac(mac, ESP_MAC_BT);
        char name[20];
        snprintf(name, sizeof(name), "CardKVM-%02X%02X", mac[4], mac[5]);
        btName = name;
        bleBegin(name);
    }
    drawHome(true);
}

void loop() {
    static uint32_t lastDraw = 0;
    serviceAll();

    M5Cardputer.update();
    if (M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed() && !powerKey()) {
        Keyboard_Class::KeysState st = M5Cardputer.Keyboard.keysState();
        char k = 0;
        for (char c : st.word) k = tolower(c);
        if (st.opt) {
            // shortcuts for those who know them
            if (k == 'r') ESP.restart();
            else if (k == 'w') { networkMenu(true); startServers(); }
            else if (k == 'p') { Input t; t.text = "p"; keysPikvm(t); }
            else if (k == 'n') { newPinAndKick(); flash("New web PIN: " + webPin); }
            else if (k == 'm') kvm.mouseMode = kvm.mouseMode == KVM_MOUSE_REL ? KVM_MOUSE_ABS : KVM_MOUSE_REL;
            else if (st.word.empty() && st.hid_keys.empty()) localKeyboard();
        } else if (st.enter || st.word.size()) {
            mainMenu();
        }
        lastDraw = 0;
    }
    if (lastDraw == 0) { drawHome(true); lastDraw = millis(); }
    else if (millis() - lastDraw > 250) {
        drawHome();           // redraws only if something changed
        lastDraw = millis();
    }
    delay(1);
}
