# Cardputer-KVM

Turn an **M5Stack Cardputer ADV** into a pocket KVM: keyboard and mouse of a PC, BIOS included.

**[Website](https://roxxevans.github.io/cardputer-kvm/) · [Downloads](https://github.com/Roxxevans/cardputer-kvm/releases/latest)**

- **On its own:** plug the Cardputer into the PC to rescue and an HDMI-USB dongle into your laptop, open the Cardputer's web page and you have video, keyboard and mouse. No Raspberry Pi, no network other than the Cardputer's own hotspot.
- **With an old Raspberry Pi (2/3):** it becomes a wireless PiKVM. The Cardputer replaces PiKVM's wired *Pico HID*, so the Pi can sit anywhere in WiFi range, and you get a preview of the PC screen on the Cardputer itself.

It is not meant to compete with ready-made IP-KVMs (JetKVM, NanoKVM, GL.iNet Comet…): those have H.264, virtual media and power control. Cardputer-KVM is for people who already have a Cardputer, and maybe a Pi in a drawer.

The Cardputer plugs into the target PC over USB-C and appears as a normal USB keyboard and mouse. That includes a boot keyboard, so it works in the BIOS. It can be controlled in two ways:

- **PiKVM** (e.g. a Raspberry Pi 3 with an HDMI-USB dongle), over WiFi: the two boxes stay separate, anywhere in WiFi range. The Cardputer emulates PiKVM's official *Pico HID*, so PiKVM needs no patches.
- **Its own web page**, from any browser on the same network. The video comes either from an HDMI-USB dongle plugged into the computer you are looking from (the browser opens it like a webcam) or from PiKVM.

It can also act as a **Bluetooth keyboard and mouse** for the target instead of USB.

> On the devices it uses the short name **CardKVM** (hotspot and Bluetooth `CardKVM-XXXX`, `cardkvm.local`, the `cardkvm-*` commands on the Pi).
>
> **Version 1.0.1.** In daily use with PiKVM over WiFi and with the web page. Bluetooth output to the
> target and a few recent web features are tested in an automated browser harness but not yet on
> real hardware. Requires an ESP32-S3 with native USB; tested on the Cardputer ADV only.

<p align="center">
  <img src="docs/img/web-desktop.png" width="70%" alt="Web page on a computer (test picture as video)">
  <img src="docs/img/web-phone.png" width="22%" alt="Web page on a phone (touchpad)">
</p>

<p align="center">
  <img src="docs/img/hardware-open.jpg" width="38%" alt="Cardputer ADV and a Raspberry Pi 3 in a printed case, linked by the Grove cable">
  <img src="docs/img/hardware-stacked.jpg" width="46%" alt="Portable single-cable build: Cardputer on top of the Pi 3, Pi powered from the Grove port">
</p>
<p align="center"><i>Portable single-cable build: the Pi 3 (with the HDMI-USB dongle) is powered from the Cardputer's Grove port, one USB-C cable to the PC. Yes, it looks rough: a proper enclosure is on the way.</i></p>

## Features

**Cardputer (firmware)**
- Three USB HID interfaces, with descriptors identical to PiKVM's Pico HID:
  - boot keyboard (works in the BIOS);
  - absolute mouse;
  - boot relative mouse.
- PiKVM *serial HID* protocol over **TCP (port 5005)**. Only one Pi is accepted: the first that connects (pairing, reset with opt+P).
- **Preview of the PC screen** on the Cardputer's own display (240×135): one open connection to the Pi, which decodes the dongle's JPEG straight at 1/8 scale (DCT scaling), works only when the screen changes and prepares the next picture while the Cardputer draws. Zoom and pan, type on the PC while watching it, and a **magnifier that follows the mouse pointer** like Windows Magnifier: the Pi finds the pointer in the picture (two small spots of change between frames, ignoring what keeps changing), so it works whatever moves the mouse.
- **Existing WiFi on demand** (from the Cardputer or from the web page), always temporary: a restart goes back to the hotspot.
  - The Cardputer tries the network with its hotspot still on, then hands network and password to the Pi, which keeps them in memory only (`/run`).
  - The Pi reconnects from the home network with a one-time key, and only then does the hotspot go off.
  - The web page follows the Cardputer to its new address (`/id` check, PIN carried in the URL fragment). The Cardputer also answers as `cardkvm.local`.
- **Pi terminal in the page:** a root shell on the Pi (xterm.js served by the Pi, no Internet needed), with a key bar for phones.
- WiFi: its own **hotspot** by default (`CardKVM-XXXX`, IP 192.168.4.1):
  - its own DHCP server with **reservations** (MAC → fixed IP, up to 8), set from the Cardputer;
  - the paired Pi's IP is reserved automatically, so it keeps its address whatever order devices reconnect in;
  - list of connected devices (IP, name, signal, which one is the Pi and which ones have the page open), disconnect;
  - 1 to 8 devices at the same time (default 4).
- **Web page** on port 80, plus a WebSocket on port 81:
  - protected by a 6-digit PIN shown on the screen;
  - blocks for 30 seconds after 5 wrong attempts.
- **Bluetooth LE** (NimBLE), selectable from the menu: HID keyboard + mouse to the PC instead of USB.
- **Smooth mouse:** moves arriving from the page are spread into 1 ms steps.
- Bruce-style menus, local keyboard mode (Cardputer keys go to the PC), and screen redraws only when something changes.

**Web page**
- **Video:** HDMI-USB dongle on the viewing computer (webcam API), or **PiKVM's stream** (MJPEG from the Pi).
  The page reads PiKVM's stream itself, always draws the newest frame and shows the real resolution, fps, bandwidth and **delay**
  (from ustreamer's grab time to the screen, using the Pi's clock from `/time`). On phones a local cursor shows where the pointer lands without waiting for the video.
- **F… key:** any function key F1–F24 from a picker, with sticky modifiers.
- **Resolution / FPS:**
  - dongle: choose the capture mode;
  - PiKVM: the list comes from kvmd and changes are applied there.
- **Zoom:**
  - computer: buttons, and the zoomed area follows the mouse like a magnifier;
  - phone: pinch to zoom, two fingers to pan.
  - The pointer always lands on the right spot of the PC screen.
- **Mouse:** absolute (click on the picture) or relative (pointer lock, for the BIOS).
- **Phone touchpad:**
  - drag to move, tap to click;
  - double-tap-and-hold to drag;
  - two fingers for right click / scroll.
- **Buttons:**
  - sticky Ctrl / Alt / Shift / Win;
  - arrows, Tab, Backspace, Esc, Del, F-keys;
  - Ctrl+Alt+Del, Alt+Tab, "hold click".
- **Text:**
  - *Direct* mode: every key goes out immediately, phone keyboards and autocorrect included;
  - *Paste* mode: types a long text;
  - Italian and US layouts.
- **Esc goes to the PC; Shift+Esc stops controlling it** (releases keys, pointer and fullscreen). Fullscreen uses Chrome's keyboard lock so shortcuts reach the PC too. With the relative mouse outside fullscreen the browser itself takes Esc to release the pointer.

**Raspberry Pi (PiKVM) side**, standard-library Python only, nothing to install from pacman:
- `cardkvm-net` turns the Cardputer's TCP port into the virtual serial device `/dev/kvmd-hid-net` used by kvmd.
- `cardkvm-video` relays ustreamer's MJPEG on port 8099:
  - protected by a code that the Pi hands to the Cardputer, which passes it to the page only after the PIN;
  - can read and change resolution/FPS through kvmd's local API;
  - low latency on slow WiFi: one reader keeps the latest frame and every viewer always gets the newest one,
    with at most one frame queued (`TCP_NOTSENT_LOWAT`), little data in flight (96 KB send buffer, BBR when available); frames the link can't carry are skipped instead of
    piling up (on a simulated 1.5 MB/s link the delay drops from about 2.5 s to about 0.2 s at the same frame rate).
- WiFi power saving is switched off on the Pi (`iw dev wlan0 set power_save off`), since on the Pi 3 it adds
  hundreds of milliseconds of latency.
- `cardkvm-mode wifi|off|status`: `wifi` points kvmd at the Cardputer, `off` gives PiKVM its own keyboard/mouse back, `status` shows what is set up (and the video code).
- `cardkvm-video` also serves `/preview` (small JPEG for the Cardputer's screen) and the terminal.

## How it fits together

```
                        HDMI                     USB
 Target PC  ===============================>  dongle  ==>  Raspberry Pi 3 (PiKVM)  ──┐
     ^                                                                               │ WiFi (TCP 5005)
     │ USB-C (keyboard + mouse)   or   Bluetooth                                     │ + preview
     └────────────────────────────  Cardputer ADV  <─────────────────────────────────┘
                                         ^
                                         │ WiFi (WebSocket)
                                     web browser  (video: local dongle, or PiKVM on :8099)
```

You do not need PiKVM. If the dongle is plugged into the computer you are looking from, the Cardputer plus a browser is a complete KVM.

## Quick start

### 1. Flash the Cardputer
- **With [Launcher](https://github.com/bmorcelli/Launcher):** copy `Cardputer-KVM-launcher.bin` (from the releases, or from your own build) to the SD card and start it.
- **With esptool:**
  ```
  esptool.py --chip esp32s3 write_flash 0x0 Cardputer-KVM-launcher.bin
  ```

It always starts with its own hotspot (`CardKVM-XXXX`, password on the screen). An existing WiFi network can be joined from *Menu → Network* or from the web page, until the next restart.

### 2. Use the web page (no PiKVM needed)
1. Open `http://<Cardputer IP>` in **Chrome**. With the hotspot it is `http://192.168.4.1`.
2. Enter the PIN from *Menu → Web page*.
3. Plug the HDMI-USB dongle into the computer you are using and pick it in the video menu.

Browsers only give camera access to *secure* pages. Use one of these:
- click **"Download the page"** and open the saved file in Chrome; it keeps working with that Cardputer;
- or allow the Cardputer once at `chrome://flags/#unsafely-treat-insecure-origin-as-secure`.

Safari does not allow either. Phones work without video, as a touchpad.

### 3. Optional: PiKVM
Use the **DIY V1 HDMI-USB image for the Pi 3**. On a Pi 3 Model B the dongle must sit in the **bottom-right USB port**, otherwise `/dev/kvmd-video` is not created. Then copy the `pi/` folder to the Pi and run:

```
cd pi && chmod +x install.sh cardkvm-* && ./install.sh 192.168.4.1 CardKVM-XXXX <hotspot password>
```

This configures kvmd to use the Cardputer, installs the video relay, and connects the Pi's WiFi to the Cardputer's hotspot.

To check the setup:
```
cardkvm-mode status
journalctl -u cardkvm-net -f
```

**Do not run `pacman -Sy <pkg>` on an out-of-date PiKVM** (partial upgrade); use `pikvm-update`.

To give the Pi back to PiKVM alone: `cardkvm-mode off`.

### Power
- **Two ways to power the Pi:**
  - *its own USB power supply* (the usual way): no extra wires between the two, and the Pi can stay far from the Cardputer, anywhere in WiFi range;
  - *from the Cardputer*, for a compact single-cable build (below).
- **Powering the Pi from the Cardputer:** the Pi 3 runs from the Cardputer's Grove 5V (red = 5V, black = GND to the Pi's 5V and GND pins), so a single USB cable to the PC powers everything and the Cardputer battery keeps the Pi alive while the PC restarts. The Pi reports under-voltage (`vcgencmd get_throttled` ≠ `0x0`); in our tests video and control were unaffected, but for a permanent setup a proper Pi power supply is safer.
- **Power switch:** with the switch ON the battery charges and bridges PC restarts; with it OFF the battery is disconnected and the Cardputer runs only from USB. Tip: **ON for short sessions** (or when the PC restarts often), **OFF for long or permanent use**, so the battery is not kept at 100% all the time.
- **Menu → Power:** the screen dims after 30 s and turns off after 2 min without Cardputer keys (the first key only wakes it; never in the PC preview), with the CPU at 160 MHz while it is off. If the Cardputer runs on battery (no USB from the PC) and drops to 10% for a minute, it asks the Pi to shut down cleanly (`cardkvm-net` runs `systemctl poweroff`), so the SD card is safe when the battery runs out. The web page shows the battery level and warns below 20%.
- **Web page in fullscreen** keeps the phone/computer screen on (Screen Wake Lock), where the browser allows it: only on secure pages (the downloaded page, or the Chrome flag above).

### Cardputer controls
- **Enter:** opens the menu (web page and PIN, network, PiKVM, PC preview, local keyboard, PiKVM mouse mode, USB/Bluetooth output, power, restart). Use `;` `.` to move and `` ` `` to go back.
- **Preview:** `;` `.` `,` `/` pan, `+` `-` zoom, `0` whole screen, `m` magnifier (when zoomed the view follows the mouse pointer), `opt` sends the keys to the PC (press it again to stop), `` ` `` leaves.
- **Network → Enter** (with the hotspot on): connected devices, DHCP reservations, hotspot slots, change network.
- **Shortcuts:**
  - `opt` local keyboard;
  - `opt+W` network;
  - `opt+P` forget the paired Pi;
  - `opt+N` new PIN;
  - `opt+M` mouse mode;
  - `opt+R` restart.

## Building

PlatformIO with `espressif32@6.10.0` (Arduino-ESP32 2.0.17); library versions are pinned in `platformio.ini`.

```
cd firmware && pio run
```

The build embeds `web/index.html` into the firmware (`tools/pre_build.py`) and writes `.pio/build/cardputer/Cardputer-KVM-launcher.bin` (`tools/post_merge.py`).

Notes:
- TinyUSB is used with a custom HID class driver (`src/hidusb.cpp`), because Arduino's prebuilt TinyUSB only has one HID interface.
- M5GFX/M5Unified are pinned to 0.2.x: 0.3.x changed the Cardputer's base display rotation.

### Tests
```
cd firmware/tests
g++ -O2 -o smooth_test smooth_test.cpp ../src/smooth.cpp ../src/kvmproto.cpp && ./smooth_test
g++ -O2 -o web_test web_test.cpp ../src/kvmproto.cpp && ./web_test
g++ -O2 -o shim shim.cpp ../src/kvmproto.cpp && KVMD_SRC=/path/to/kvmd python3 test.py   # real kvmd frames
cd .. && python3 tests/web_e2e.py          # browser test (playwright, websockets, pillow)
python3 ../pi/tests/video_test.py          # Pi video relay (includes the slow-link latency bench)
python3 ../pi/tests/net_test.py            # Pi bridge: frames, home WiFi handover, way back (fake systemctl/wpa_cli)
python3 tests/pv_client_test.py           # the Cardputer's real preview task (compiled on the PC) against cardkvm-video
python3 ../pi/tests/cursor_bench.py 240 3  # pointer tracking on synthetic frames (desktop, video, text caret)
g++ -O2 -shared -fPIC -o /tmp/libdhcpcore.so tests/dhcp_capi.cpp src/dhcpcore.cpp
g++ -O2 -o /tmp/dhcp_host tests/dhcp_host.cpp src/dhcpcore.cpp
sudo python3 tests/dhcp_test.py            # DHCP server: packets (scapy) + real udhcpc/dhclient in netns
```

## Protocols

- **PiKVM ↔ Cardputer:** kvmd's serial HID frames:
  - 8 bytes: `0x33`, command, 4 arguments, CRC16 (poly 0xA001, big-endian); responses start with `0x34`;
  - over TCP, `cardkvm-net` first sends one text line `CARDKVM-VIDEO <code> <port>\n`;
  - text lines can go both ways between frames (frames start with `0x33`/`0x34`, lines with `C`):
    - Cardputer → Pi: `CARDKVM-WIFI <ssid hex> <password hex> <cardputer ip> <key>`, `CARDKVM-WIFI-OFF`, `CARDKVM-POWEROFF` (battery almost empty);
    - Pi → Cardputer: `CARDKVM-WIFI-OK` / `CARDKVM-WIFI-FAIL <why>`, and `CARDKVM-KEY <key>` as the first line when connecting from the home network.
- **Page ↔ Cardputer (WebSocket on :81):**
  - text `PIN:123456` → `OK` / `NO` / `WAIT`;
  - then binary commands:
    - `[1, mcu_key, down]` — key;
    - `[2, buttons, dx_lo, dx_hi, dy_lo, dy_hi, wheel]` — relative mouse;
    - `[3]` — release all;
    - `[4, buttons, x_lo, x_hi, y_lo, y_hi, wheel]` — absolute mouse, 0..32767;
  - the Cardputer sends `S,<pc online>,<leds>,<pi ip>,<video code>,<video port>,<battery %>,<pi shut down>` every second, only to authorized clients (battery -1 = unknown); a page that hears nothing for 7 s opens a new connection;
  - network (authorized clients): `WIFI?`, `WIFI-SCAN`, `WIFI-JOIN\n<ssid>\n<password>`, `WIFI-AP` → JSON `{"t":"wifi",...}` / `{"t":"scan","list":[...]}`.
- **Preview:** `GET /pv?t=<code>&w=240&h=135` stays open; the Cardputer sends `N <zoom> <x> <y> <mouse x> <mouse y>\n` (mouse 0..32767 or -1) when ready, the Pi answers `P <bytes> <cx> <cy>\n` + JPEG of exactly w×h (cx, cy = pointer found in the picture, 0..10000 or -1) or `W\n` when there is no video yet. `/preview?t=…&w&h&z&x&y` returns a single picture.
- **Pi terminal:** `http://<pi>:8099/term?t=<code>` and WebSocket `/termws` (text = keystrokes, binary `[1,cols16,rows16]` = resize).

## Security notes
- On your local network or the Cardputer's WPA2 hotspot, keyboard and mouse traffic is plain HTTP/WebSocket. The PIN keeps other devices out but does not encrypt anything. Use it on networks you trust.
- The PiKVM link accepts only the first paired IP, or a connection presenting the one-time key of the current WiFi change. The video relay requires its code.
- The **terminal is a root shell** protected by the same code as the video (sent to the page only after the PIN), over plain HTTP. Turn it off with `CARDKVM_TERM=0` in `/etc/kvmd/cardkvm-video.env`.
- When moving to an existing WiFi, its password travels from the Cardputer to the Pi over their WiFi link (WPA2 hotspot) and is kept in RAM on the Pi (`/run`); the Cardputer saves the last one in its flash to offer it again.
- Bluetooth HID uses "Just Works" pairing. While the Cardputer is advertising, anyone nearby can pair with it.

## Credits and license
- [PiKVM / kvmd](https://github.com/pikvm/kvmd) (GPL-3.0): the serial HID protocol and the Pico HID USB descriptors are reproduced, and the key table (`firmware/tools/keymap.csv`) is copied from kvmd.
- [M5Stack](https://github.com/m5stack) M5GFX / M5Unified / M5Cardputer.
- [arduinoWebSockets](https://github.com/Links2004/arduinoWebSockets).
- [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino).
- [Launcher](https://github.com/bmorcelli/Launcher).

Cardputer-KVM is released under the **GNU GPL v3.0** (see `LICENSE`).

---

## In italiano

Cardputer-KVM trasforma il **Cardputer ADV** in un KVM tascabile: tastiera e mouse di un PC, BIOS compreso.
- **Da solo:** il Cardputer nel PC da sistemare, il dongle HDMI-USB nel tuo portatile, e dalla sua pagina web hai video, tastiera e mouse. Niente Raspberry Pi.
- **Con un vecchio Raspberry Pi (2/3):** diventa un PiKVM senza fili, al posto del Pico HID collegato con i cavetti, e in più vedi l'anteprima del PC sullo schermo del Cardputer.

Non vuole fare concorrenza ai KVM già pronti (JetKVM, NanoKVM, GL.iNet Comet…), che hanno H.264, ISO virtuali e accensione del PC: è per chi ha già un Cardputer, e magari un Pi nel cassetto. Versione 1.0.1. Sui dispositivi usa il nome corto CardKVM (hotspot `CardKVM-XXXX`, comandi `cardkvm-*` sul Pi).

Si collega al PC in USB-C, oppure in Bluetooth. Riceve i comandi da due parti:
- **PiKVM**, via WiFi (i due restano separati). Il Cardputer emula il "Pico HID" ufficiale, quindi PiKVM non va modificato.
- **La sua pagina web**: il video arriva da un dongle HDMI-USB collegato al computer da cui guardi (lo apre come una webcam) oppure da PiKVM.

Sullo schermo del Cardputer c'è anche l'**anteprima dello schermo del PC** (Menu → PC preview), con zoom, lente che segue la freccia del mouse come quella di Windows (`m`) e la possibilità di scrivere sul PC mentre la guardi (`opt`).

I menu del Cardputer, la pagina web e i messaggi sono in inglese; qui sotto i nomi dei menu sono scritti come appaiono.

**Per iniziare**
1. Carica `Cardputer-KVM-launcher.bin` col Launcher.
2. Il Cardputer parte sempre con il suo hotspot `CardKVM-XXXX` (192.168.4.1). Da Menu → Network → Invio: WiFi esistente (temporanea), dispositivi collegati, riserve DHCP (l'IP del Pi si riserva da solo) e numero di posti.
3. Apri `http://<IP del Cardputer>` in Chrome e inserisci il PIN che trovi in Menu → Web page.

**Con PiKVM**
- Immagine DIY V1 HDMI-USB per Pi 3, con il dongle nella porta USB in basso a destra.
- Poi lancia `pi/install.sh 192.168.4.1 <hotspot> <password>`. Il codice del video passa da solo dal Pi al Cardputer e dal Cardputer alla pagina.

**Nella pagina**
- Video dal dongle o da PiKVM, con scelta di risoluzione e FPS.
- Pulsante **Network**: collega il Cardputer (e il Pi, da solo) a una WiFi esistente e sposta la pagina al nuovo indirizzo; al riavvio si torna all'hotspot. Pulsante **Terminal**: shell del Pi nella pagina. Il video di PiKVM mostra sempre l'ultimo fotogramma (con il WiFi lento si perdono fotogrammi, non tempo) e in alto a sinistra fps e banda reali.
- Zoom: pulsanti dal computer, pizzico dal telefono.
- Mouse assoluto o relativo.
- Touchpad dal telefono: doppio tocco e tieni per trascinare.
- Ctrl/Alt/Maiusc/Win a scatto, frecce, tasti F. Esc va al PC; **Maiusc+Esc** smette di comandarlo.
- Controllo dal Pi: `cardkvm-mode status`.
- Testo in modalità *Direct* o *Paste*, con tastiera italiana o US.

**Alimentazione**
- Il Pi si alimenta in due modi: con il suo alimentatore USB, come sempre (nessun filo tra i due, e il Pi può stare lontano, ovunque arrivi il WiFi), oppure dal Cardputer, per la versione compatta a un solo cavo.
- Il Pi 3 si può alimentare dalla Grove del Cardputer (5V e GND): un solo cavo USB al PC e la batteria tiene acceso tutto durante i riavvii del PC. Il Pi segnala sottotensione, ma nelle nostre prove video e controllo vanno bene.
- Interruttore: **ON per usi brevi** (o se il PC si riavvia spesso), **OFF per usi lunghi o fissi**, così la batteria non resta sempre al 100%. Su OFF la batteria è scollegata e va tutto dalla USB.
- Menu → Power: lo schermo si abbassa dopo 30 s e si spegne dopo 2 min (il primo tasto lo riaccende soltanto; mai nell'anteprima). A batteria, sotto il 10%, il Cardputer fa spegnere il Pi in modo pulito. La pagina mostra la batteria e avvisa sotto il 20%; a schermo intero tiene acceso lo schermo del telefono o del PC (solo sulle pagine sicure).

**Avvertenze**
- Per il video Chrome vuole una pagina "sicura": usa "Download the page" oppure il flag indicato sopra. Safari non va.
- Su PiKVM non fare `pacman -Sy <pacchetto>` se il sistema non è aggiornato: usa `pikvm-update`.
- Il traffico sulla rete locale non è cifrato: usalo su reti di cui ti fidi.

Licenza: GPL-3.0, perché alcune parti derivano da PiKVM.
