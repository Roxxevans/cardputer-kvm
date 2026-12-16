# Runs the Cardputer's real preview task (src/main.cpp, compiled on the PC with pv_shim.h) against
# the real cardkvm-video and a fake ustreamer showing a moving pointer.   python3 tests/pv_client_test.py
import io, os, re, socket, subprocess, sys, threading, time
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
PI = os.path.join(ROOT, '..', 'pi')
src = open(os.path.join(ROOT, 'src', 'main.cpp')).read()
a = src.index('static const int PV_MAX = 24 * 1024;'); b = src.index('static String pvHostNow(')   # up to the task, without the screen side
open('/tmp/pvcode.inc', 'w').write(src[a:b])
host = open(os.path.join(HERE, 'pv_host.cpp')).read().replace('#include "pvcode.inc"', '#include "/tmp/pvcode.inc"')
open('/tmp/pv_host.cpp', 'w').write(host)
subprocess.check_call(['g++', '-O2', '-std=c++17', '-pthread', '-I', HERE, '-o', '/tmp/pv_host', '/tmp/pv_host.cpp'])
sys.path.insert(0, os.path.join(PI, 'tests')); 
import cursor_bench as cb
from PIL import Image, ImageDraw
frames = []
for i in range(60):
    x = 200 + i * 25
    im = cb.bg.copy(); ImageDraw.Draw(im).polygon([(x + p, 540 + q) for p, q in cb.ARROW], fill=(255, 255, 255), outline=(0, 0, 0))
    bb = io.BytesIO(); im.save(bb, 'JPEG', quality=90); frames.append(bb.getvalue())
SOCK = '/tmp/pv-ustreamer.sock'
def ust():
    if os.path.exists(SOCK): os.unlink(SOCK)
    s = socket.socket(socket.AF_UNIX); s.bind(SOCK); s.listen(5)
    while True:
        c, _ = s.accept()
        def sv(c):
            c.recv(999)
            try:
                c.sendall(b'HTTP/1.0 200 OK\r\n\r\n'); i = 0
                while True:
                    j = frames[i % 60]; c.sendall(b'--b\r\nContent-Length: %d\r\n\r\n' % len(j) + j + b'\r\n'); i += 1; time.sleep(1 / 15)
            except OSError: pass
        threading.Thread(target=sv, args=(c,), daemon=True).start()
threading.Thread(target=ust, daemon=True).start(); time.sleep(.2)
p = subprocess.Popen(['python3', os.path.join(PI, 'cardkvm-video')], env=dict(os.environ, CARDKVM_VIDEO_SOCK=SOCK, CARDKVM_VIDEO_PORT='18555', CARDKVM_VIDEO_TOKEN='tk'), stdout=subprocess.DEVNULL)
time.sleep(.8)
out = subprocess.run(['/tmp/pv_host', 'tk', '18555', '5'], capture_output=True, text=True).stdout
p.terminate()
ok = tot = 0
def chk(n, c):
    global ok, tot; tot += 1; ok += bool(c); print(('OK  ' if c else 'FAIL'), n)
fr = [tuple(map(int, m)) for m in re.findall(r'frame (\d+) len (\d+) cx (-?\d+) cy (-?\d+) err 0 t (\d+)', out)]
chk(f'the Cardputer receives pictures ({len(fr)} in 5 s, 15 fps source)', len(fr) >= 50)
cxs = [f[2] for f in fr if f[2] >= 0]
chk('the pointer found by the Pi moves like the real one (left to right)', len(cxs) > 20 and sum(b > a for a, b in zip(cxs, cxs[1:])) > len(cxs) * 0.6)
from PIL import ImageChops, ImageStat
cv = cb._cv
def mad(a, b): return sum(ImageStat.Stat(ImageChops.difference(a.convert('RGB'), b.convert('RGB'))).mean) / 3
late = Image.open('/tmp/pv_f%03d.jpg' % (len(fr) - 5))
z2 = Image.open(io.BytesIO(cv.make_preview(frames[0], 240, 135, 2, 0.25, 0.25)))
z1 = Image.open(io.BytesIO(cv.make_preview(frames[0], 240, 135, 1, 0.5, 0.5)))
chk(f'after zoom x2 the top-left quarter is shown (difference {mad(late, z2):.1f} vs {mad(late, z1):.1f} without zoom)', late.size == (240, 135) and mad(late, z2) < mad(late, z1) / 3)
print(f'{ok}/{tot}')
sys.exit(0 if ok == tot else 1)
