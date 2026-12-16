# Tests cardkvm-net: kvmd frames both ways, home WiFi handed over by the Cardputer (in memory only),
# reconnect with the key, back to the hotspot (on request and by itself). Fake systemctl/wpa_cli.
import hashlib, json, os, shutil, socket, subprocess, sys, tempfile, threading, time
HERE = os.path.dirname(os.path.abspath(__file__))
NET = os.environ.get('CARDKVM_NET', os.path.join(HERE, '..', 'CardKVM-Pi3', 'cardkvm-net'))
if not os.path.exists(NET): NET = os.path.join(HERE, '..', 'cardkvm-net')
ok = tot = 0
def chk(n, c):
    global ok, tot; tot += 1; ok += bool(c); print(('OK  ' if c else 'FAIL'), n)

T = tempfile.mkdtemp(prefix='cardkvm-net-')
BIN = os.path.join(T, 'bin'); os.makedirs(BIN)
CALLS = os.path.join(T, 'calls')
open(os.path.join(BIN, 'systemctl'), 'w').write(f'''#!/bin/sh
echo "systemctl $*" >> {CALLS}
[ "$1" = is-active ] && {{ cat {T}/wpa_active 2>/dev/null || echo inactive; }}
exit 0
''')
open(os.path.join(BIN, 'wpa_cli'), 'w').write(f'''#!/bin/sh
echo "wpa_cli $*" >> {CALLS}
case "$*" in *scan_results*) printf 'bssid / frequency / signal level / flags / ssid\\n02:00:00:00:00:01\\t2437\\t-40\\t[WPA2-PSK-CCMP][ESS]\\t%s\\n' "$(cat {T}/visible 2>/dev/null)";; esac
exit 0
''')
for f in ('systemctl', 'wpa_cli'): os.chmod(os.path.join(BIN, f), 0o755)
CONF = os.path.join(T, 'wpa_supplicant-wlan0.conf')
open(CONF, 'w').write('network={\n\tssid="CardKVM-AB12"\n\t#psk="secret123"\n\tpsk=0123abcd\n}\n')
RUN = os.path.join(T, 'run'); DROP = os.path.join(T, 'dropin')
env = dict(os.environ, PATH=BIN + ':' + os.environ['PATH'], CARDKVM_RUN=RUN, CARDKVM_DROPIN_DIR=DROP, CARDKVM_WPA_CONF=CONF,
           CARDKVM_LINK=os.path.join(T, 'kvmd-hid-net'), CARDKVM_HOST='127.0.0.1', CARDKVM_PORT='15005',
           CARDKVM_VIDEO_TOKEN='tok123', CARDKVM_VIDEO_PORT='8099')

class Card:
    """fake Cardputer: accepts on ip:15005"""
    def __init__(self, ip):
        self.s = socket.socket(); self.s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.s.bind((ip, 15005)); self.s.listen(2); self.s.settimeout(8)
    def accept(self):
        c, _ = self.s.accept(); c.settimeout(5); return c
    def close(self): self.s.close()
def readline(c):
    b = b''
    while not b.endswith(b'\n'):
        d = c.recv(1)
        if not d: break
        b += d
    return b.decode().strip()
def run():
    return subprocess.Popen(['python3', NET], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
def calls():
    try: return open(CALLS).read()
    except OSError: return ''
def frame(magic, cmd):
    return bytes([magic, cmd, 0, 0, 0, 0, 0, 0])

# 1) normal: video line, frames both ways
card = Card('127.0.0.1'); p = run(); c = card.accept()
chk('first the video line', readline(c) == 'CARDKVM-VIDEO tok123 8099')
time.sleep(0.3); tty = os.path.realpath(env['CARDKVM_LINK'])
fd = os.open(tty, os.O_RDWR | os.O_NOCTTY)
os.write(fd, frame(0x33, 1)); got = c.recv(8)
chk('PiKVM command -> Cardputer', got == frame(0x33, 1))
c.sendall(frame(0x34, 0x20)[:5]); time.sleep(0.1); c.sendall(frame(0x34, 0x20)[5:])
time.sleep(0.2); chk('Cardputer reply -> PiKVM (even when split)', os.read(fd, 64) == frame(0x34, 0x20))
# 2) home WiFi while wpa_supplicant is not active -> FAIL, nothing changes
c.sendall(b'CARDKVM-WIFI ' + b'Home'.hex().encode() + b' ' + b'password1'.hex().encode() + b' 127.0.0.2 k3y\n')
l = readline(c)
chk('wpa_supplicant off: answers FAIL and touches nothing', l.startswith('CARDKVM-WIFI-FAIL') and not os.path.exists(DROP))
# 3) home WiFi, wpa active
open(os.path.join(T, 'wpa_active'), 'w').write('active\n')
os.write(fd, frame(0x33, 2)); c.sendall(b'CARDKVM-WIFI ' + 'Home Net'.encode().hex().encode() + b' ' + b'pass"word 1'.hex().encode() + b' 127.0.0.2 k3y\n')
data = b''
while b'CARDKVM-WIFI' not in data: data += c.recv(64)
chk('PiKVM command and confirmation do not mix', data == frame(0x33, 2) + b'CARDKVM-WIFI-OK\n')
time.sleep(1.5)
tmp = open(os.path.join(RUN, 'wpa_supplicant-wlan0.conf')).read()
psk = hashlib.pbkdf2_hmac('sha1', b'pass"word 1', b'Home Net', 4096, 32).hex()
chk('home network: name in hex, PSK computed, preferred (10)', f'ssid={"Home Net".encode().hex()}' in tmp and f'psk={psk}' in tmp and 'priority=10' in tmp)
chk('hotspot still there as fallback (5)', 'ssid="CardKVM-AB12"' in tmp and 'priority=5' in tmp and 'ctrl_interface=' in tmp)
drop = open(os.path.join(DROP, 'cardkvm.conf')).read()
chk('temporary drop-in in /run for wpa_supplicant', 'ExecStart=\n' in drop and '-c' + os.path.join(RUN, 'wpa_supplicant-wlan0.conf') in drop)
chk('normal configuration untouched', open(CONF).read().startswith('network={\n\tssid="CardKVM-AB12"'))
chk('wpa_supplicant reloaded', 'systemctl daemon-reload' in calls() and 'systemctl restart wpa_supplicant@wlan0.service' in calls())
st = json.load(open(os.path.join(RUN, 'home.json')))
chk('state: Cardputer IP, key, hotspot name', st['ip'] == '127.0.0.2' and st['key'] == 'k3y' and st['hotspot'] == 'CardKVM-AB12')
os.close(fd); c.close(); p.wait(5); card.close()
# 4) reconnect from the home network with the key
home = Card('127.0.0.2'); p = run(); c = home.accept()
chk('from the home network it introduces itself with the key', readline(c) == 'CARDKVM-KEY k3y' and readline(c) == 'CARDKVM-VIDEO tok123 8099')
open(CALLS, 'w').close()
c.sendall(b'CARDKVM-WIFI-OFF\n'); time.sleep(1.5)
chk('CARDKVM-WIFI-OFF: back to the normal configuration', not os.path.exists(os.path.join(DROP, 'cardkvm.conf')) and not os.path.exists(os.path.join(RUN, 'home.json'))
    and 'systemctl restart wpa_supplicant@wlan0.service' in calls())
c.close(); p.wait(5); home.close()
# 5) WiFi open network (no password) + way back by itself
card = Card('127.0.0.1'); p = run(); c = card.accept(); readline(c)
c.sendall(b'CARDKVM-WIFI ' + b'Guests'.hex().encode() + b'  127.0.0.3 kk\n')
chk('open network (no password)', readline(c) == 'CARDKVM-WIFI-OK')
time.sleep(1.2); chk('...key_mgmt=NONE', 'key_mgmt=NONE' in open(os.path.join(RUN, 'wpa_supplicant-wlan0.conf')).read())
c.close(); p.wait(5); card.close()
open(CALLS, 'w').close()
r = subprocess.run(['python3', NET], env=env, capture_output=True, text=True, timeout=30)
chk('Cardputer missing: the time is recorded', os.path.exists(os.path.join(RUN, 'fail_since')) and os.path.exists(os.path.join(RUN, 'home.json')))
open(os.path.join(RUN, 'fail_since'), 'w').write(str(time.time() - 40))
open(os.path.join(T, 'visible'), 'w').write('OtherNet')
subprocess.run(['python3', NET], env=env, capture_output=True, text=True, timeout=30)
chk('after 30 s, hotspot not visible: stays on the home network', os.path.exists(os.path.join(RUN, 'home.json')) and 'scan_results' in calls())
open(os.path.join(T, 'visible'), 'w').write('CardKVM-AB12')
subprocess.run(['python3', NET], env=env, capture_output=True, text=True, timeout=30)
chk('Cardputer hotspot visible again: goes back by itself', not os.path.exists(os.path.join(RUN, 'home.json')) and not os.path.exists(os.path.join(DROP, 'cardkvm.conf')))
# 6) Cardputer battery almost empty: the Pi shuts down cleanly
card = Card('127.0.0.1'); p = run(); c = card.accept(); readline(c)
open(CALLS, 'w').close()
c.sendall(b'CARDKVM-POWEROFF\n'); time.sleep(1.2)
chk('CARDKVM-POWEROFF: the Pi shuts down (systemctl poweroff)', 'systemctl poweroff' in calls())
c.close(); p.wait(5); card.close()
shutil.rmtree(T)
print(f'{ok}/{tot}')
