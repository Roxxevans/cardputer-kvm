# Changelog

## 1.0.1 (2026-12-16)

- Project renamed **Cardputer-KVM** ("CardKVM" was too easy to confuse in searches). Device names stay `CardKVM-XXXX` and the Pi commands stay `cardkvm-*`, so existing setups keep working: only the Cardputer firmware needs updating.
- USB device name "Cardputer-KVM HID"; firmware version shown in Menu → Power.

## 1.0.0 (2026-12-16)

First public release.

**Cardputer firmware**
- USB keyboard (boot, works in the BIOS), absolute and relative mouse, with PiKVM's Pico HID descriptors; or Bluetooth LE keyboard and mouse.
- PiKVM serial HID over WiFi (TCP 5005), paired with the first Pi that connects.
- Own hotspot with DHCP server (reservations, device list); existing WiFi on demand, handed to the Pi and dropped on restart.
- Web page (PIN): video from an HDMI-USB dongle on the viewing computer or from PiKVM, absolute/relative mouse, phone touchpad, text typing (Italian/US layouts), F1–F24, zoom, Pi terminal, network panel, battery level; reconnects by itself when a link dies.
- PC preview on the Cardputer screen with zoom, pan and a magnifier that follows the mouse pointer.
- Power: screen dims and turns off, lower CPU clock with the screen off, clean Pi shutdown when the battery runs out on battery power.
- Page served straight from flash and preview memory reserved at boot: no memory exhaustion on long use.

**Raspberry Pi package**
- `cardkvm-net`: virtual serial for kvmd linked to the Cardputer, temporary home WiFi, clean shutdown on request.
- `cardkvm-video`: low-latency MJPEG relay, PiKVM resolution/FPS, preview stream with pointer tracking, web terminal.
- `cardkvm-mode wifi|off|status`; PiKVM starts at 1280×720.
