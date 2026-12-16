# Feeds real kvmd request frames (from a PiKVM kvmd checkout) to the protocol logic compiled on the host.
#   g++ -O2 -o shim shim.cpp ../src/kvmproto.cpp && KVMD_SRC=/path/to/kvmd python3 test.py
import os, sys, subprocess
sys.path.insert(0, os.environ.get('KVMD_SRC', os.path.join(os.path.dirname(__file__), '..', '..', '..', 'kvmd')))
from kvmd.plugins.hid._mcu import proto
from kvmd.mouse import MouseRange
from evdev import ecodes as E
p = subprocess.Popen(['./shim'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
ok=True; t=0
def send(line):
    p.stdin.write(line+'\n'); p.stdin.flush()
def ev(e, extra=None):
    global t; t+=10
    send(f"F {e.make_request().hex() if hasattr(e,'make_request') else e.hex()} {t}")
    send("L 0" if extra is None else extra)  # sync marker
    out=[]
    while True:
        l=p.stdout.readline().strip()
        out.append(l)
        if l.startswith('RESP'): return out
def check(n,c):
    global ok; print(('PASS ' if c else 'FAIL ')+n); ok&=bool(c)
def rep(o,kind): return [bytes.fromhex(x.split()[1]) for x in o if x.startswith(kind)]
def resp(o): return bytes.fromhex(o[-1].split()[1])
o=ev(proto.REQUEST_PING); r=resp(o); check('PING ok + CRC valid for kvmd', proto.check_response(r) and r[1]&0x80)
o=ev(proto.KeyEvent(E.KEY_DELETE,True)); check('Delete pressed -> 0x4c', rep(o,'KBD')==[bytes([0,0,0x4c,0,0,0,0,0])])
o=ev(proto.KeyEvent(E.KEY_LEFTCTRL,True)); check('Ctrl -> mod 01', rep(o,'KBD')[0][0]==1)
o=ev(proto.KeyEvent(E.KEY_LEFTALT,True)); check('Ctrl+Alt+Del', rep(o,'KBD')[0][:3]==bytes([5,0,0x4c]))
o=ev(proto.ClearEvent()); check('Clear', rep(o,'KBD')[0]==bytes(8))
o=ev(proto.MouseMoveEvent(0,0)); check('Abs centre', rep(o,'ABS')==[bytes([0,0,0x40,0,0x40,0])])
o=ev(proto.MouseMoveEvent(MouseRange.MAX,MouseRange.MIN)); a=rep(o,'ABS')[0]; check('Abs corner x=32767 y=0', a[1]|a[2]<<8==32767 and a[3]|a[4]<<8==0)
o=ev(proto.MouseButtonEvent(E.BTN_LEFT,True)); check('Left click', rep(o,'ABS')[0][0]==1)
o=ev(proto.MouseButtonEvent(E.BTN_LEFT,False)); check('Release', rep(o,'ABS')[0][0]==0)
o=ev(proto.SetMouseOutputEvent('usb_rel')); check('Switch to relative', proto.get_active_mouse(resp(o)[2])=='usb_rel')
o=ev(proto.MouseRelativeEvent(-3,4)); check('Rel -3,+4', rep(o,'REL')==[bytes([0,0xfd,4,0])])
o=ev(proto.MouseWheelEvent(0,1)); check('Wheel up (rel)', rep(o,'REL')==[bytes([0,0,0,1])])
o=ev(proto.REQUEST_PING, "L 2"); o=ev(proto.REQUEST_PING); check('Caps Lock reported', resp(o)[1]&0x01)
send("U 0"); o=ev(proto.REQUEST_PING); check('PC off -> offline', resp(o)[1]&0x18==0x18); send("U 1")
o=ev(proto.REQUEST_REPEAT); check('REPEAT', resp(o)[1]&0x80)
bad=bytearray(proto.REQUEST_PING); bad[4]^=1; o=ev(bytes(bad)); check('bad CRC -> 0x40', resp(o)[1]==0x40)
# timeout: 3 bytes then silence
t+=10; send(f"F {proto.REQUEST_PING[:3].hex()} {t}"); send(f"T {t+50}"); send(f"T {t+150}"); send("L 0")
l=p.stdout.readline().strip(); r=bytes.fromhex(l.split()[1]); check('Half packet -> timeout 0x48', r[1]==0x48 and proto.check_response(r))
o=ev(proto.REQUEST_PING); check('Recovers after timeout', resp(o)[1]&0x80)
p.kill(); print('ALL OK' if ok else 'ERRORS')
