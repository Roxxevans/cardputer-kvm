# Bench for the cursor tracker: synthetic 1080p desktop, moving arrow, a video playing in a corner
# and a blinking text caret; frames go through JPEG and the same 1/8 decode as the preview.
# Frames with the pointer over the playing video are not counted (it cannot be seen there).
#   python3 cursor_bench.py [frames per path] [paths]
import io, math, random, sys, os, importlib.machinery, importlib.util
from PIL import Image, ImageDraw
HERE = os.path.dirname(os.path.abspath(__file__))
_VIDEO = os.environ.get('CARDKVM_VIDEO_PY') or next(p for p in (os.path.join(HERE, '..', 'CardKVM-Pi3', 'cardkvm-video'), os.path.join(HERE, '..', 'cardkvm-video')) if os.path.exists(p))
_ld = importlib.machinery.SourceFileLoader('cardkvm_video', _VIDEO)
_cv = importlib.util.module_from_spec(importlib.util.spec_from_loader('cardkvm_video', _ld)); _ld.exec_module(_cv)
CursorTracker = _cv.CursorTracker
random.seed(3)
W, H = 1920, 1080
bg = Image.new('RGB', (W, H), (36, 74, 120)); d = ImageDraw.Draw(bg)
for i in range(6):   # windows with text
    x0, y0 = random.randint(0, 1300), random.randint(0, 600)
    d.rectangle((x0, y0, x0 + 560, y0 + 380), fill=(235, 235, 235)); d.rectangle((x0, y0, x0 + 560, y0 + 28), fill=(60, 60, 70))
    for yy in range(y0 + 40, y0 + 370, 18): d.text((x0 + 10, yy), ''.join(random.choice('abcdefghij klmnop') for _ in range(60)), fill=(20, 20, 20))
ARROW = [(0, 0), (0, 17), (4, 13), (7, 19), (10, 18), (7, 12), (12, 12)]
def frame(t, cx, cy, video, caret):
    im = bg.copy(); dd = ImageDraw.Draw(im)
    if video:   # 'video' playing in the lower right corner
        n = Image.effect_noise((160, 90), 80).resize((640, 360)).convert('RGB')
        im.paste(n, (1240, 680))
    if caret: dd.rectangle((300, 200, 302, 218), fill=(0, 0, 0))
    pts = [(cx + x * 1.0, cy + y * 1.0) for x, y in ARROW]
    dd.polygon(pts, fill=(255, 255, 255), outline=(0, 0, 0))
    b = io.BytesIO(); im.save(b, 'JPEG', quality=90); j = b.getvalue()
    p = Image.open(io.BytesIO(j)); p.draft('RGB', (240, 135)); return p.convert('RGB')
def path(n):
    pts, x, y = [], 900.0, 500.0
    i = 0
    while len(pts) < n:
        kind = random.choice(['move', 'move', 'pause', 'jump'])
        if kind == 'pause':
            pts += [(x, y)] * random.randint(3, 10)
        elif kind == 'jump':
            x, y = random.uniform(50, W - 50), random.uniform(50, H - 50); pts.append((x, y))
        else:
            tx, ty, steps = random.uniform(50, W - 50), random.uniform(50, H - 50), random.randint(5, 20)
            for k in range(steps):
                x += (tx - x) / (steps - k); y += (ty - y) / (steps - k); pts.append((x, y))
    return pts[:n]
VIDEO_BOX = (1240 - 20, 680 - 20, 1880 + 10, 1040 + 10)   # pointer over the playing video: nobody can see it there
def run(seed, video, n=240):
    tr = CursorTracker(); P = path(n); ok = known = view = cnt = 0; errs = []
    if seed: tr.seed(P[0][0] / W, P[0][1] / H)
    for i, (x, y) in enumerate(P):
        caret = (i // 4) % 2 == 0
        pos = tr.feed(frame(i, x, y, video, caret))
        if i <= 5 or (video and VIDEO_BOX[0] <= x <= VIDEO_BOX[2] and VIDEO_BOX[1] <= y <= VIDEO_BOX[3]):
            continue
        cnt += 1
        if pos is not None:
            known += 1; e = math.hypot(pos[0] * W - (x + 5), pos[1] * H - (y + 9)); errs.append(e); ok += e < 60; view += e < 240
    n2 = max(1, cnt)
    return known / n2 * 100, ok / n2 * 100, sorted(errs)[len(errs) // 2] if errs else -1, view / n2 * 100
if __name__ == '__main__':
    N = int(sys.argv[1]) if len(sys.argv) > 1 else 240
    R = int(sys.argv[2]) if len(sys.argv) > 2 else 1     # how many random paths to average
    for seed in (True, False):
        for video in (False, True):
            rs = [run(seed, video, N) for _ in range(R)]
            k, o, med, v = (sum(r[j] for r in rs) / R for j in range(4))
            print(f"{'with start position' if seed else 'without start position':24} {'video on ' if video else 'no video '}: known {k:5.1f}%  within 60 px {o:5.1f}%  pointer in the x4 view {v:5.1f}%  median error {med:4.0f} px")
