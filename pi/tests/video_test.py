# Tests cardkvm-video against a fake ustreamer (unix socket sending multipart MJPEG) and a fake kvmd API.
#   python3 pi/tests/video_test.py
import os, socket, subprocess, threading, time, urllib.request, urllib.error
SOCK = '/tmp/fake-ustreamer.sock'
import io
from PIL import Image
_im = Image.new('RGB', (1920, 1080), (0, 0, 200)); _im.paste((220, 0, 0), (0, 0, 960, 540))   # red top-left
_b = io.BytesIO(); _im.save(_b, 'JPEG', quality=90); JPEG = _b.getvalue()
def fake_ustreamer():
    if os.path.exists(SOCK): os.unlink(SOCK)
    s = socket.socket(socket.AF_UNIX); s.bind(SOCK); s.listen(5)
    while True:
        c, _ = s.accept()
        def serve(c):
            req = c.recv(1024).decode()
            path = req.split()[1]
            try:
                if path == '/snapshot':
                    c.sendall(b'HTTP/1.0 200 OK\r\nContent-Type: image/jpeg\r\n\r\n' + JPEG)
                else:
                    c.sendall(b'HTTP/1.0 200 OK\r\nContent-Type: multipart/x-mixed-replace;boundary=bnd\r\n\r\n')
                    for _ in range(5):
                        c.sendall(b'--bnd\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\nX-UStreamer-Grab-End-Time: 123.456789\r\n\r\n' % len(JPEG) + JPEG + b'\r\n')
                        time.sleep(0.05)
            finally:
                c.close()
        threading.Thread(target=serve, args=(c,), daemon=True).start()
threading.Thread(target=fake_ustreamer, daemon=True).start(); time.sleep(0.2)
# fake kvmd (API on the unix socket)
import json
KSOCK = '/tmp/fake-kvmd.sock'; KSTATE = {'resolution': '1920x1080', 'desired_fps': 30}; KCALLS = []
def fake_kvmd():
    if os.path.exists(KSOCK): os.unlink(KSOCK)
    s = socket.socket(socket.AF_UNIX); s.bind(KSOCK); s.listen(5)
    while True:
        c, _ = s.accept(); req = c.recv(2048).decode(); line = req.split('\r\n')[0]; KCALLS.append(line)
        method, path = line.split()[:2]
        if path.startswith('/streamer/set_params'):
            for kv in path.split('?', 1)[1].split('&'):
                k, v = kv.split('='); KSTATE[k] = int(v) if k == 'desired_fps' else v
            body = {'ok': True, 'result': {}}
        else:
            body = {'ok': True, 'result': {'params': dict(KSTATE), 'applied': dict(KSTATE),
                    'limits': {'available_resolutions': ['1920x1080', '1280x720', '800x600'], 'desired_fps': {'min': 0, 'max': 70}}}}
        b = json.dumps(body).encode()
        c.sendall(b'HTTP/1.0 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n' % len(b) + b); c.close()
threading.Thread(target=fake_kvmd, daemon=True).start(); time.sleep(0.2)
env = dict(os.environ, CARDKVM_KVMD_SOCK=KSOCK, CARDKVM_VIDEO_SOCK=SOCK, CARDKVM_VIDEO_PORT='18099', CARDKVM_VIDEO_TOKEN='abc123')
VIDEO_PY = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'cardkvm-video')
p = subprocess.Popen(['python3', VIDEO_PY], env=env); time.sleep(0.7)
ok = tot = 0
def chk(n, c):
    global ok, tot; tot += 1; ok += bool(c); print(('OK  ' if c else 'FAIL'), n)
def get(path):
    try:
        r = urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:18099' + path), timeout=3)
        return r.status, r.headers.get('Content-Type'), r.read()
    except urllib.error.HTTPError as e: return e.code, None, b''
op = urllib.request.build_opener(urllib.request.ProxyHandler({})); urllib.request.install_opener(op)
st, ct, body = get('/stream?t=abc123')
chk('stream with the right code: MJPEG with the ustreamer frames', st == 200 and 'multipart' in ct and 'boundary=cardkvmframe' in ct
    and body.count(JPEG) >= 1 and body.startswith(b'--cardkvmframe\r\n'))
chk('stream: boundary right after each frame (Chrome shows it without waiting for the next)',
    body.count(JPEG + b'\r\n--cardkvmframe\r\n') == body.count(JPEG))
chk('stream: ustreamer grab time passed to the page (X-Grab, X-Pi)', b'X-Grab: 123.4568\r\n' in body and b'X-Pi: ' in body)
st, ct, tb = get('/time?t=abc123'); tj = json.loads(tb)
chk('/time: Pi clock (monotonic), allowed for the page', st == 200 and abs(tj['mono'] - time.monotonic()) < 2 and get('/time?t=no')[0] == 403)
st, ct, body = get('/snapshot?t=abc123'); chk('snapshot', st == 200 and body == JPEG)
chk('wrong code -> 403', get('/stream?t=nope')[0] == 403)
chk('no code -> 403', get('/stream')[0] == 403)
chk('other path -> 404', get('/etc/passwd?t=abc123')[0] == 404)
st, ct, body = get('/params?t=abc123'); j = json.loads(body)
chk('params: resolution and list from the Pi', st == 200 and j['resolution'] == '1920x1080' and '1280x720' in j['resolutions'] and j['fps'] == 30)
r = urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:18099/params?t=abc123&resolution=1280x720&desired_fps=15', method='POST'), timeout=3)
j = json.loads(r.read()); acao = r.headers.get('Access-Control-Allow-Origin')
chk('params POST: changes resolution and FPS in PiKVM', j['resolution'] == '1280x720' and j['fps'] == 15 and any('set_params?resolution=1280x720&desired_fps=15' in c for c in KCALLS))
chk('params: allowed for the Cardputer page (CORS)', acao == '*')
try: urllib.request.urlopen(urllib.request.Request('http://127.0.0.1:18099/params?t=no&resolution=800x600', method='POST'), timeout=3); bad = 200
except urllib.error.HTTPError as e: bad = e.code
chk('params with a wrong code -> 403, no changes', bad == 403 and KSTATE['resolution'] == '1280x720')
HERE = os.path.dirname(os.path.abspath(__file__))
r = subprocess.run(['python3', os.path.join(HERE, 'latency_bench.py'), os.path.join(HERE, '..', 'cardkvm-video'), '1.5', '120'],
                   capture_output=True, text=True, timeout=60)
print('   ', r.stdout.strip())
med = int(r.stdout.split('median ')[1].split(' ms')[0]) if 'median' in r.stdout else 99999
chk('slow WiFi (1.5 MB/s, 120 KB per frame): median delay under 400 ms', med < 400)
# preview for the Cardputer
st, ct, pv = get('/preview?t=abc123&w=240&h=135')
p1 = Image.open(io.BytesIO(pv))
chk(f'preview 240x135, small ({len(pv)} bytes)', st == 200 and ct == 'image/jpeg' and p1.size == (240, 135) and len(pv) < 15000)
r, g, b = p1.getpixel((60, 34)); r2, g2, b2 = p1.getpixel((180, 100))
chk('preview: whole screen (red top-left, blue bottom-right)', r > 150 and b < 80 and b2 > 150 and r2 < 80)
p2 = Image.open(io.BytesIO(get('/preview?t=abc123&w=240&h=135&z=2&x=0.25&y=0.25')[2]))
chk('preview zoom x2 on the top-left quarter: all red', all(p2.getpixel(pt)[0] > 150 and p2.getpixel(pt)[2] < 80 for pt in ((5, 5), (234, 129), (120, 67))))
p3 = Image.open(io.BytesIO(get('/preview?t=abc123&w=100&h=100')[2]))
chk('preview with another aspect ratio: black bars, right size', p3.size == (100, 100) and max(p3.getpixel((50, 3))) < 30 and p3.getpixel((50, 50))[2] > 150)
chk('preview without code -> 403', get('/preview?t=no')[0] == 403)
# streaming preview (/pv): one connection, the Cardputer asks, the Pi answers with JPEG and pointer
def pv_open():
    c = socket.create_connection(('127.0.0.1', 18099), timeout=5); c.sendall(b'GET /pv?t=abc123&w=240&h=135 HTTP/1.0\r\n\r\n')
    f = c.makefile('rb'); head = b''
    while not head.endswith(b'\r\n\r\n'): head += f.read(1)
    return c, f, head
def pv_get(c, f, line):
    c.sendall(line)
    while True:
        h = f.readline().split()
        if h and h[0] == b'P':
            return Image.open(io.BytesIO(f.read(int(h[1])))), int(h[2]), int(h[3])
        if not h or h[0] != b'W': return None, 0, 0
c, f, head = pv_open()
chk('/pv: answer 200, connection stays open', b' 200 ' in head.split(b'\r\n')[0])
im, cx, cy = pv_get(c, f, b'N 1 0.5 0.5 -1 -1\n')
chk('/pv: whole 240x135 picture', im is not None and im.size == (240, 135) and im.getpixel((60, 34))[0] > 150 and im.getpixel((180, 100))[2] > 150)
red = False
for _ in range(4):
    im, cx, cy = pv_get(c, f, b'N 2 0.25 0.25 -1 -1\n')
    if im and all(im.getpixel(pt)[0] > 150 and im.getpixel(pt)[2] < 80 for pt in ((5, 5), (234, 129))): red = True; break
chk('/pv: the zoom changes even on a still screen (x2 top-left: all red)', red)
im, cx, cy = pv_get(c, f, b'N 2 0.25 0.25 16384 8192\n')
for _ in range(3):
    if cx >= 0: break
    im, cx, cy = pv_get(c, f, b'N 2 0.25 0.25 -1 -1\n')
chk(f'/pv: mouse position sent by the Cardputer -> pointer known ({cx}, {cy})', abs(cx - 5000) < 30 and abs(cy - 2500) < 30)
f.close(); c.close()
r = subprocess.run(['python3', os.path.join(os.path.dirname(os.path.abspath(__file__)), 'cursor_bench.py'), '120', '3'],
                   capture_output=True, text=True, timeout=120, env=dict(os.environ, CARDKVM_VIDEO_PY=VIDEO_PY))
lines = [l for l in r.stdout.splitlines() if 'x4 view' in l]
for l in lines: print('   ', l)
vis = [float(l.split('x4 view')[1].split('%')[0]) for l in lines]
chk('pointer found in the picture (desktop, video, text cursor): in the x4 view in >= 80% of frames', len(vis) == 4 and min(vis) >= 80)
os.unlink(SOCK)
chk('ustreamer off -> 503', get('/stream?t=abc123')[0] == 503 and get('/preview?t=abc123')[0] == 503)
p.terminate()
print(f'{ok}/{tot}')
