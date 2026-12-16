# Latency bench for cardkvm-video: fake ustreamer at 30 fps, slow client (limited link)
# usage: python3 latency_bench.py <relay> [rate_MBps] [frame_KB]
import os, socket, struct, subprocess, sys, threading, time, statistics
RELAY = sys.argv[1]; RATE = float(sys.argv[2]) * 1e6 if len(sys.argv) > 2 else 1.5e6
FRAME = int(sys.argv[3]) * 1024 if len(sys.argv) > 3 else 120 * 1024
SOCK = '/tmp/bench-ustreamer.sock'; PORT = 18199
latest = [None, 0]; cv = threading.Condition()
def producer():
    while True:
        jpg = b'\xff\xd8' + struct.pack('<d', time.time()) + b'x' * (FRAME - 12) + b'\xff\xd9'
        with cv: latest[0] = jpg; latest[1] += 1; cv.notify_all()
        time.sleep(1 / 30)
def ustreamer():
    # like ustreamer: a client gets a new frame only once its previous one is written out
    if os.path.exists(SOCK): os.unlink(SOCK)
    s = socket.socket(socket.AF_UNIX); s.bind(SOCK); s.listen(5)
    while True:
        c, _ = s.accept()
        def serve(c):
            c.recv(1024); seq = 0
            try:
                c.sendall(b'HTTP/1.0 200 OK\r\nContent-Type: multipart/x-mixed-replace;boundary=boundarydonotcross\r\n\r\n')
                while True:
                    with cv:
                        cv.wait_for(lambda: latest[1] != seq); jpg, seq = latest[0], latest[1]
                    c.sendall(b'--boundarydonotcross\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n\r\n' % len(jpg) + jpg + b'\r\n')
            except OSError: pass
            finally: c.close()
        threading.Thread(target=serve, args=(c,), daemon=True).start()
threading.Thread(target=producer, daemon=True).start(); threading.Thread(target=ustreamer, daemon=True).start(); time.sleep(0.3)
env = dict(os.environ, CARDKVM_VIDEO_SOCK=SOCK, CARDKVM_VIDEO_PORT=str(PORT), CARDKVM_VIDEO_TOKEN='t', CARDKVM_KVMD_SOCK='/nonexistent')
p = subprocess.Popen(['python3', RELAY], env=env, stdout=subprocess.DEVNULL); time.sleep(0.8)
c = socket.socket(); c.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)  # ~ data in flight on the air
c.connect(('127.0.0.1', PORT)); c.sendall(b'GET /stream?t=t HTTP/1.0\r\n\r\n')
buf = b''; ages = []; t0 = time.time(); got = 0; frames = 0
while time.time() - t0 < 12:
    want = 16384; d = c.recv(want); got += len(d); buf += d
    # throttle reading to RATE bytes/s
    lag = got / RATE - (time.time() - t0)
    if lag > 0: time.sleep(lag)
    while True:
        i = buf.find(b'\xff\xd8')
        if i < 0 or len(buf) < i + 10: break
        ts = struct.unpack('<d', buf[i + 2:i + 10])[0]; j = buf.find(b'\xff\xd9', i + 10)
        if j < 0: break
        if time.time() - t0 > 4: ages.append(time.time() - ts); frames += 1
        buf = buf[j + 2:]
p.terminate()
ages.sort()
print(f'{os.path.basename(RELAY)}: link {RATE/1e6:.1f} MB/s, frame {FRAME//1024} KB -> {frames/8:.1f} fps, '
      f'delay median {statistics.median(ages)*1000:.0f} ms, p90 {ages[int(len(ages)*.9)]*1000:.0f} ms, max {ages[-1]*1000:.0f} ms')
