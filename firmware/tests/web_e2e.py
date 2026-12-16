# End-to-end test of the web page in Chromium (Playwright) with a fake Cardputer (same protocol as the
# firmware), a fake webcam instead of the dongle, and the real cardkvm-video service
# in front of a fake ustreamer/kvmd.   Usage: python3 tests/web_e2e.py   (needs: playwright, websockets, pillow)
import asyncio, csv, json, os, sys, threading, time, http.server, functools
import websockets
from playwright.sync_api import sync_playwright

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
KM = {r['web_name']: int(r['mcu_code']) for r in csv.DictReader(open(os.path.join(ROOT, 'tools', 'keymap.csv')))}
HTML = open(os.path.join(ROOT, 'web', 'index.html'), encoding='utf-8').read().replace('/*KEYMAP*/{}', json.dumps(KM))
# fake name pointing to 127.0.0.1: for the browser it is just some network address (insecure page)
LAN_IP = 'cardkvm.test'
PIN = '123456'
msgs = []

# ---- fake Cardputer: WebSocket on port 81 ----
WIFI = {'t': 'wifi', 'mode': 'ap', 'st': 'idle', 'ssid': '', 'ip': '', 'ap': 'CardKVM-TEST', 'apip': '192.168.4.1', 'msg': '', 'pi': 1}
wifi_cmds = []
BAT = ['80', '0']   # battery % and 'Pi shut down' sent in the status
def status_line(): return 'S,1,2,127.0.0.1,abc123,8099,' + ','.join(BAT)
SILENCE_BEFORE = [0.0]   # connections opened before this time go silent: socket open, nothing sent (dead link)
logins = []
async def ws_handler(conn):
    st = {'authed': False}
    t_open = time.time()
    silent = lambda: t_open < SILENCE_BEFORE[0]
    async def status():   # like the firmware: status every second to authorized pages
        while True:
            await asyncio.sleep(1)
            if st['authed'] and not silent(): await conn.send(status_line())
    st_task = asyncio.ensure_future(status())
    try:
        async for m in conn:
            if silent(): continue
            if isinstance(m, str):
                if st['authed'] and m.startswith('WIFI'):
                    wifi_cmds.append(m)
                    if m == 'WIFI?': await conn.send(json.dumps(WIFI))
                    elif m == 'WIFI-SCAN':
                        await asyncio.sleep(0.3)
                        await conn.send(json.dumps({'t': 'scan', 'list': [{'s': 'Home <Net>', 'r': -50, 'o': 0, 'k': 1}, {'s': 'Guests', 'r': -72, 'o': 1, 'k': 0}]}))
                    elif m.startswith('WIFI-JOIN\n'):
                        _, ssid, pw = m.split('\n')
                        await conn.send(json.dumps(dict(WIFI, st='joining', ssid=ssid)))
                        await asyncio.sleep(0.4)
                        if ssid == 'Guests':
                            await conn.send(json.dumps(dict(WIFI, st='fail', ssid=ssid, msg='network not found')))
                        else:
                            await conn.send(json.dumps(dict(WIFI, mode='both', st='pi', ssid=ssid, ip='127.0.0.2')))
                            await asyncio.sleep(0.4)
                            await conn.send(json.dumps(dict(WIFI, mode='both', st='ok', ssid=ssid, ip='127.0.0.2')))
                    continue
                if m == 'PIN:' + PIN:
                    st['authed'] = True; logins.append(time.time())
                    await conn.send('OK'); await conn.send(status_line()); await conn.send(json.dumps(WIFI))
                else:
                    await conn.send('NO')
            elif st['authed']:
                msgs.append(list(m))
    finally:
        st_task.cancel()

def ws_thread():
    async def main():
        async with websockets.serve(ws_handler, '0.0.0.0', 81):
            await asyncio.Future()
    asyncio.run(main())

class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == '/id':   # the Cardputer at its new address
            b = json.dumps({'cardkvm': 1, 'name': 'CardKVM-TEST'}).encode()
            self.send_response(200); self.send_header('Content-Type', 'application/json'); self.send_header('Access-Control-Allow-Origin', '*')
            self.send_header('Content-Length', str(len(b))); self.end_headers(); self.wfile.write(b); return
        b = HTML.encode()
        self.send_response(200); self.send_header('Content-Type', 'text/html; charset=utf-8')
        self.send_header('Content-Length', str(len(b))); self.end_headers(); self.wfile.write(b)
    def log_message(self, *a): pass

# fake ustreamer (real JPEGs) + the real cardkvm-video service on port 8099
import io, socket, subprocess
from PIL import Image
_buf = io.BytesIO(); Image.new('RGB', (320, 180), (30, 90, 160)).save(_buf, 'JPEG'); JPEG = _buf.getvalue()
USOCK = '/tmp/e2e-ustreamer.sock'
def fake_ustreamer():
    if os.path.exists(USOCK): os.unlink(USOCK)
    srv_s = socket.socket(socket.AF_UNIX); srv_s.bind(USOCK); srv_s.listen(5)
    while True:
        c, _ = srv_s.accept()
        def serve(c):
            try:
                c.recv(1024)
                c.sendall(b'HTTP/1.0 200 OK\r\nContent-Type: multipart/x-mixed-replace;boundary=bnd\r\n\r\n')
                for _ in range(200):
                    c.sendall(b'--bnd\r\nContent-Type: image/jpeg\r\nContent-Length: %d\r\n\r\n' % len(JPEG) + JPEG + b'\r\n'); time.sleep(0.1)
            except OSError: pass
            finally: c.close()
        threading.Thread(target=serve, args=(c,), daemon=True).start()
threading.Thread(target=fake_ustreamer, daemon=True).start()
# fake kvmd (PiKVM API on the unix socket): resolution and FPS
KSOCK = '/tmp/e2e-kvmd.sock'; KSTATE = {'resolution': '1920x1080', 'desired_fps': 30}
def fake_kvmd():
    if os.path.exists(KSOCK): os.unlink(KSOCK)
    ks = socket.socket(socket.AF_UNIX); ks.bind(KSOCK); ks.listen(5)
    while True:
        c, _ = ks.accept(); line = c.recv(2048).decode().split('\r\n')[0]; path = line.split()[1]
        if path.startswith('/streamer/set_params'):
            for kv in path.split('?', 1)[1].split('&'):
                k, v = kv.split('='); KSTATE[k] = int(v) if k == 'desired_fps' else v
            body = {'ok': True, 'result': {}}
        else:
            body = {'ok': True, 'result': {'params': dict(KSTATE), 'applied': dict(KSTATE),
                    'limits': {'available_resolutions': ['1920x1080', '1280x720', '800x600'], 'desired_fps': {'min': 0, 'max': 60}}}}
        b = json.dumps(body).encode()
        c.sendall(b'HTTP/1.0 200 OK\r\nContent-Type: application/json\r\nContent-Length: %d\r\n\r\n' % len(b) + b); c.close()
threading.Thread(target=fake_kvmd, daemon=True).start()
XTERM_DIR = os.path.join(ROOT, '..', 'pi', 'xterm')
VIDEO = subprocess.Popen(['python3', os.path.join(ROOT, '..', 'pi', 'cardkvm-video')],
    env=dict(os.environ, CARDKVM_KVMD_SOCK=KSOCK, CARDKVM_VIDEO_SOCK=USOCK, CARDKVM_VIDEO_PORT='8099', CARDKVM_VIDEO_TOKEN='abc123',
             CARDKVM_XTERM=XTERM_DIR, CARDKVM_SHELL='/bin/bash'))

threading.Thread(target=ws_thread, daemon=True).start()
srv = http.server.ThreadingHTTPServer(('0.0.0.0', 8080), H)
threading.Thread(target=srv.serve_forever, daemon=True).start()
# the Cardputer's "new address" after the network change: 127.0.0.2, port 80
srv2 = http.server.ThreadingHTTPServer(('127.0.0.2', 80), H)
threading.Thread(target=srv2.serve_forever, daemon=True).start()
time.sleep(0.5)

ok = tot = 0
def chk(name, cond):
    global ok, tot
    tot += 1; ok += bool(cond); print(('OK  ' if cond else 'FAIL'), name)

def wait_for(pred, t=3):
    end = time.time() + t
    while time.time() < end:
        if pred(): return True
        time.sleep(0.05)
    return False

with sync_playwright() as p:
    br = p.chromium.launch(args=['--use-fake-ui-for-media-stream', '--use-fake-device-for-media-stream', '--no-proxy-server', '--host-resolver-rules=MAP cardkvm.test 127.0.0.1'])
    ctx = br.new_context(viewport={'width': 1280, 'height': 800}, accept_downloads=True)
    pg = ctx.new_page()
    errors = []
    pg.on('pageerror', lambda e: errors.append(str(e)))
    pg.goto('http://localhost:8080/')

    # wrong PIN, then the right one
    pg.fill('#pin', '000000'); pg.dispatch_event('#pin', 'input')
    pg.wait_for_timeout(400)
    chk('wrong PIN: error message', 'Wrong' in pg.inner_text('#err'))
    pg.fill('#pin', PIN); pg.dispatch_event('#pin', 'input')
    pg.wait_for_selector('#app:not(.hidden)', timeout=3000)
    chk('right PIN: the panel appears', pg.is_visible('#screen'))
    chk('status: Cardputer and PC green, Caps on',
        wait_for(lambda: 'on' in pg.get_attribute('#dPc', 'class')) and 'Caps' in pg.inner_text('#leds'))
    chk('"webcam" video playing',
        wait_for(lambda: pg.evaluate("document.getElementById('vid').videoWidth") > 0, 5))
    chk('dongle listed in the menu', pg.evaluate("document.getElementById('cam').options.length") >= 1)

    box = pg.locator('#screen').bounding_box()
    vw, vh = pg.evaluate("[vid.videoWidth, vid.videoHeight]")
    cx, cy = box['x'] + box['width'] / 2, box['y'] + box['height'] / 2

    # zoom (computer): the zoomed part follows the mouse, the pointed spot stays right
    for _ in range(3): pg.click('#bZoomIn')
    chk('zoom: 195%', pg.inner_text('#bZoom1') == '195%')
    pg.mouse.move(cx, cy); pg.wait_for_timeout(100)
    chk('zoom: picture enlarged', 'scale(1.95' in (pg.evaluate("vid.style.transform") or ''))
    pg.click('#bZoom1')
    chk('zoom: back to 100%', pg.inner_text('#bZoom1') == '100%' and not pg.evaluate("vid.style.transform"))

    # first click: only activates
    msgs.clear()
    pg.mouse.click(cx, cy); pg.wait_for_timeout(300)
    chk('first click activates without clicking on the PC', not any(m[0] == 4 and m[1] for m in msgs))
    chk('area active', 'active' in pg.get_attribute('#screen', 'class'))

    # absolute mouse
    msgs.clear()
    pg.mouse.move(cx + 1, cy); pg.wait_for_timeout(200)
    a = [m for m in msgs if m[0] == 4]
    x = a[-1][2] | a[-1][3] << 8 if a else -1; y = a[-1][4] | a[-1][5] << 8 if a else -1
    chk(f'mouse in the centre -> about 16384 ({x},{y})', abs(x - 16384) < 400 and abs(y - 16384) < 400)
    # top-left corner of the picture (taking the black bars into account)
    sc = min(box['width'] / vw, box['height'] / vh)
    ox, oy = (box['width'] - vw * sc) / 2, (box['height'] - vh * sc) / 2
    msgs.clear(); pg.mouse.move(box['x'] + ox + 1, box['y'] + oy + 1); pg.wait_for_timeout(200)
    a = [m for m in msgs if m[0] == 4]
    x = a[-1][2] | a[-1][3] << 8; y = a[-1][4] | a[-1][5] << 8
    chk(f'picture corner -> about 0,0 ({x},{y})', x < 200 and y < 200)
    msgs.clear(); pg.mouse.move(box['x'] + 2, box['y'] + 2); pg.wait_for_timeout(200)
    a = [m for m in msgs if m[0] == 4]
    chk('outside the picture (black bars) -> clamped to the edge', a and (a[-1][2] | a[-1][3] << 8) <= 32767)

    msgs.clear()
    pg.mouse.move(cx, cy); pg.mouse.down(); pg.mouse.up(); pg.wait_for_timeout(200)
    b = [m[1] for m in msgs if m[0] == 4]
    chk('left click: pressed then released', 1 in b and b[-1] == 0)
    msgs.clear(); pg.mouse.click(cx, cy, button='right'); pg.wait_for_timeout(200)
    chk('right click', 2 in [m[1] for m in msgs if m[0] == 4])
    msgs.clear(); pg.mouse.wheel(0, 120); pg.wait_for_timeout(200)
    chk('wheel down', any(m[0] == 4 and m[6] == 255 for m in msgs))

    # keyboard
    msgs.clear()
    pg.keyboard.down('a'); pg.keyboard.up('a'); pg.wait_for_timeout(150)
    chk('key A pressed and released', [1, KM['KeyA'], 1] in msgs and [1, KM['KeyA'], 0] in msgs)
    msgs.clear(); pg.keyboard.press('Tab'); pg.wait_for_timeout(150)
    chk('Tab goes to the PC (focus unchanged)', [1, KM['Tab'], 1] in msgs and 'active' in pg.get_attribute('#screen', 'class'))
    msgs.clear(); pg.keyboard.press('F5'); pg.wait_for_timeout(300)
    chk('F5 goes to the PC and the page does not reload', [1, KM['F5'], 1] in msgs and pg.is_visible('#screen'))

    # Ctrl+Alt+Del button
    msgs.clear(); pg.click('button[data-k="ControlLeft+AltLeft+Delete"]'); pg.wait_for_timeout(300)
    keys = [m for m in msgs if m[0] == 1]
    want = [[1, KM['ControlLeft'], 1], [1, KM['AltLeft'], 1], [1, KM['Delete'], 1],
            [1, KM['Delete'], 0], [1, KM['AltLeft'], 0], [1, KM['ControlLeft'], 0]]
    chk('Ctrl+Alt+Del: right order', keys == want)
    chk('clicking outside deactivates the area and releases everything', 'active' not in pg.get_attribute('#screen', 'class') and [3] in msgs)
    msgs.clear(); pg.keyboard.press('b'); pg.wait_for_timeout(150)
    chk('with the area inactive keys do NOT go to the PC', not any(m[0] == 1 for m in msgs))

    # text typed on the PC
    def keyseq(ms): return [(m[1], m[2]) for m in ms if m[0] == 1]
    def K(n): return KM[n]
    pg.click('#bKbd')
    chk('text panel open, Direct mode', pg.is_visible('#live') and not pg.is_visible('#txt'))
    pg.select_option('#layout', 'it')
    msgs.clear(); pg.click('#live'); pg.keyboard.type('Ci', delay=30); pg.wait_for_timeout(300)
    chk('Direct: each letter is sent at once', keyseq(msgs) == [(K('ShiftLeft'),1),(K('KeyC'),1),(K('KeyC'),0),(K('ShiftLeft'),0),(K('KeyI'),1),(K('KeyI'),0)])
    chk('Direct: the field empties at every key', pg.input_value('#live').strip() == '')
    msgs.clear(); pg.keyboard.press('Backspace'); pg.wait_for_timeout(200)
    chk('Direct: backspace', keyseq(msgs) == [(K('Backspace'),1),(K('Backspace'),0)])
    msgs.clear(); pg.keyboard.press('Backspace'); pg.wait_for_timeout(150); pg.keyboard.press('Backspace'); pg.wait_for_timeout(300)
    chk('Direct: backspace as many times as you like', keyseq(msgs).count((K('Backspace'),1)) == 2)
    msgs.clear(); pg.keyboard.type('ok', delay=20); pg.keyboard.press('Enter'); pg.wait_for_timeout(300)
    chk('Direct: Enter goes to the PC', keyseq(msgs)[-2:] == [(K('Enter'),1),(K('Enter'),0)] and pg.input_value('#live').strip() == '')
    msgs.clear(); pg.keyboard.press('ArrowUp'); pg.wait_for_timeout(200)
    chk('Direct: arrow up (console history)', keyseq(msgs) == [(K('ArrowUp'),1),(K('ArrowUp'),0)])
    # after a pause nothing old must be sent again
    pg.wait_for_timeout(1200); msgs.clear(); pg.keyboard.type('x'); pg.wait_for_timeout(250)
    chk('Direct: after a pause only the new key is sent', keyseq(msgs) == [(K('KeyX'),1),(K('KeyX'),0)])
    # phone keyboard: word being composed "ciao" corrected to "Ciao", then committed
    msgs.clear()
    pg.evaluate("""() => { const l = document.getElementById('live');
      l.dispatchEvent(new CompositionEvent('compositionstart'));
      l.value = ' ciao'; l.dispatchEvent(new InputEvent('input', {isComposing: true})); }""")
    pg.wait_for_timeout(500)
    chk('phone: letters of the word being composed are sent at once', [k for k in keyseq(msgs) if k[1]] == [(K('KeyC'),1),(K('KeyI'),1),(K('KeyA'),1),(K('KeyO'),1)])
    msgs.clear()
    pg.evaluate("""() => { const l = document.getElementById('live');
      l.value = ' Ciao'; l.dispatchEvent(new InputEvent('input', {isComposing: true}));
      l.dispatchEvent(new CompositionEvent('compositionend')); }""")
    pg.wait_for_timeout(800)
    ks = keyseq(msgs)
    chk('phone: correction = 4 backspaces and retype', ks.count((K('Backspace'),1)) == 4 and (K('ShiftLeft'),1) in ks)
    chk('phone: when the word is done the field empties', pg.input_value('#live').strip() == '')
    # sticky Ctrl + letter from the phone = shortcut
    msgs.clear(); pg.click('button.mod[data-m="ControlLeft"]'); pg.click('#live')
    pg.evaluate("() => { const l = document.getElementById('live'); l.value = l.value + 'c'; l.dispatchEvent(new InputEvent('input')); }")
    pg.wait_for_timeout(300)
    chk('sticky Ctrl + c = Ctrl+C', keyseq(msgs) == [(K('ControlLeft'),1),(K('KeyC'),1),(K('KeyC'),0),(K('ControlLeft'),0)])
    pg.select_option('#tmode', 'paste')
    chk('Paste mode: big field and button', pg.is_visible('#txt') and pg.is_visible('#bType'))
    pg.select_option('#layout', 'it')
    msgs.clear(); pg.fill('#txt', 'Ab@è{~'); pg.check('#enterEnd'); pg.click('#bType')
    wait_for(lambda: 'Done' in pg.inner_text('#typeMsg'), 5)
    want = [(K('ShiftLeft'),1),(K('KeyA'),1),(K('KeyA'),0),(K('ShiftLeft'),0),
            (K('KeyB'),1),(K('KeyB'),0),
            (K('AltRight'),1),(K('Semicolon'),1),(K('Semicolon'),0),(K('AltRight'),0),
            (K('BracketLeft'),1),(K('BracketLeft'),0),
            (K('ShiftLeft'),1),(K('AltRight'),1),(K('BracketLeft'),1),(K('BracketLeft'),0),(K('AltRight'),0),(K('ShiftLeft'),0),
            (K('Enter'),1),(K('Enter'),0)]
    chk('Italian layout: Shift, AltGr and Enter in the right order', keyseq(msgs) == want)
    chk('unavailable character reported (~)', '~' in pg.inner_text('#typeMsg'))
    pg.select_option('#layout', 'us'); pg.uncheck('#enterEnd')
    pg.evaluate("document.getElementById('typeMsg').textContent=''")
    msgs.clear(); pg.fill('#txt', '@'); pg.click('#bType'); wait_for(lambda: 'Done' in pg.inner_text('#typeMsg'), 3)
    chk('US layout: @ = Shift+2', keyseq(msgs) == [(K('ShiftLeft'),1),(K('Digit2'),1),(K('Digit2'),0),(K('ShiftLeft'),0)])
    msgs.clear(); pg.fill('#txt', 'abc'); pg.keyboard.press('x'); pg.wait_for_timeout(150)
    chk('typing in the field sends no keys to the PC', not any(m[0] == 1 for m in msgs))
    # function key picker
    msgs.clear(); pg.select_option('#fsel', 'F7'); pg.wait_for_timeout(200)
    chk('F…: F7 picked, pressed at once', keyseq(msgs) == [(K('F7'), 1), (K('F7'), 0)] and pg.inner_text('#bF') == 'F7')
    msgs.clear(); pg.click('button.mod[data-m="AltLeft"]'); pg.click('#bF'); pg.wait_for_timeout(200)
    chk('F…: the button repeats it, with sticky Alt', keyseq(msgs) == [(K('AltLeft'), 1), (K('F7'), 1), (K('F7'), 0), (K('AltLeft'), 0)])
    chk('F…: all from F1 to F24', pg.locator('#fsel option').count() == 24)
    # sticky modifiers
    msgs.clear(); pg.click('button.mod[data-m="ControlLeft"]'); pg.click('button[data-k="ArrowLeft"]'); pg.wait_for_timeout(200)
    chk('Ctrl (sticky) + arrow', keyseq(msgs) == [(K('ControlLeft'),1),(K('ArrowLeft'),1),(K('ArrowLeft'),0),(K('ControlLeft'),0)])
    chk('Ctrl turns off after use', 'on' not in (pg.get_attribute('button.mod[data-m="ControlLeft"]', 'class') or ''))

    # PiKVM video
    dialogs = []
    pg.on('dialog', lambda d: (dialogs.append(d.message), d.dismiss()))
    pg.select_option('#cam', 'pikvm')
    chk('PiKVM video: picture from the Pi', wait_for(lambda: pg.evaluate("document.getElementById('pimg').naturalWidth") > 0, 5))
    chk('PiKVM video: IP and code come from the Cardputer, no prompts', not dialogs)
    chk('PiKVM video: delay measured (Pi clock)', wait_for(lambda: __import__('re').search(r'delay \d+ ms', pg.inner_text('#vstat') if pg.is_visible('#vstat') else ''), 6))
    chk('PiKVM video: indicator with resolution, fps and bandwidth', wait_for(lambda: __import__('re').search(r'320×180 · \d+ fps · [\d.]+ (MB|KB)/s', pg.inner_text('#vstat') if pg.is_visible('#vstat') else ''), 4))
    msgs.clear(); bx = pg.locator('#screen').bounding_box()
    pg.mouse.click(bx['x'] + bx['width'] / 2, bx['y'] + bx['height'] / 2); pg.wait_for_timeout(100)
    pg.mouse.click(bx['x'] + bx['width'] / 2, bx['y'] + bx['height'] / 2); pg.wait_for_timeout(200)
    a = [m for m in msgs if m[0] == 4]
    chk('PiKVM video: click on the picture -> absolute mouse in the centre', a and abs((a[-1][2] | a[-1][3] << 8) - 16384) < 400 and 1 in [m[1] for m in a])
    msgs.clear(); pg.keyboard.press('Escape'); pg.wait_for_timeout(150)
    chk('Esc goes to the PC and control stays on', keyseq(msgs) == [(K('Escape'), 1), (K('Escape'), 0)] and pg.evaluate("document.activeElement.id") == 'screen')
    msgs.clear(); pg.keyboard.press('Shift+Escape'); pg.wait_for_timeout(150)
    chk('Shift+Esc: stops controlling the PC (no Esc to the PC, keys released)', K('Escape') not in [m[1] for m in msgs if m[0] == 1]
        and [3] in msgs and pg.evaluate("document.activeElement.id") != 'screen')
    chk('PiKVM video: resolutions read from the Pi', wait_for(lambda: pg.evaluate("[...document.getElementById('res').options].map(o=>o.value).join()") == 'pi:1920x1080,pi:1280x720,pi:800x600', 3))
    pg.select_option('#res', 'pi:1280x720')
    chk('PiKVM video: resolution changed in PiKVM', wait_for(lambda: KSTATE['resolution'] == '1280x720', 3))
    pg.select_option('#fps', '15')
    chk('PiKVM video: FPS changed in PiKVM', wait_for(lambda: KSTATE['desired_fps'] == 15, 3))
    chk('PiKVM video: the video restarts after the change', wait_for(lambda: pg.evaluate("document.getElementById('pimg').naturalWidth") > 0, 5))
    pg.screenshot(path='/tmp/cardkvm-pikvm.png')
    pg.select_option('#cam', '')
    chk('back to the dongle: dongle resolutions and no FPS', 'pi:' not in pg.evaluate("[...document.getElementById('res').options].map(o=>o.value).join()") and not pg.is_visible('#fps'))

    # relative mode: sends type 2 messages
    pg.click('#bMode')
    chk('mode button -> relative', 'relative' in pg.inner_text('#bMode'))
    pg.click('#bMode')
    chk('PIN remembered', pg.evaluate("localStorage.getItem('cardkvm-pin')") == PIN)
    chk('no JavaScript errors', not errors)

    # page from a network address (insecure): instructions and downloadable page
    if LAN_IP:
        pg2 = ctx.new_page(); errs2 = []
        pg2.on('pageerror', lambda e: errs2.append(str(e)))
        pg2.goto(f'http://{LAN_IP}:8080/')
        pg2.fill('#pin', PIN); pg2.dispatch_event('#pin', 'input')
        pg2.wait_for_selector('#app:not(.hidden)', timeout=4000)
        chk('from http on the network: panel at once, video notice', pg2.is_visible('#note') and pg2.is_visible('#screen'))
        pg2.click('#aHow')
        chk('video instructions', pg2.is_visible('#bSave'))
        with pg2.expect_download() as d:
            pg2.click('#bSave')
        path = d.value.path(); saved = open(path, encoding='utf-8').read()
        chk('downloaded page has the Cardputer IP inside', f"const BAKED_HOST = '{LAN_IP}'" in saved and d.value.suggested_filename == f'Cardputer-KVM-{LAN_IP}.html')
        # opens the saved page as a file: it must connect by itself and show the video
        fpath = '/tmp/cardkvm-saved.html'; open(fpath, 'w', encoding='utf-8').write(saved)
        pg3 = ctx.new_page(); errs3 = []
        pg3.on('pageerror', lambda e: errs3.append(str(e)))
        pg3.goto('file://' + fpath)
        pg3.fill('#pin', PIN); pg3.dispatch_event('#pin', 'input')
        pg3.wait_for_selector('#app:not(.hidden)', timeout=4000)
        chk('saved page (file://): connects and shows the video',
            wait_for(lambda: pg3.evaluate("document.getElementById('vid').videoWidth") > 0, 5))
        pg3.select_option('#cam', 'pikvm')
        chk('saved page (file://): PiKVM video read by the page',
            wait_for(lambda: pg3.evaluate("document.getElementById('pimg').naturalWidth") > 0, 5))
        pg3.select_option('#cam', '')
        chk('back to the dongle: PiKVM player stopped and indicator hidden', not pg3.is_visible('#vstat') and pg3.evaluate("piCtl === null"))
        chk('no JavaScript errors (network and file)', not errs2 and not errs3)
        pg3.screenshot(path='/tmp/cardkvm-file.png')

        # phone: page over http (no video), touchpad
        mob = br.new_context(viewport={'width': 390, 'height': 800}, has_touch=True, is_mobile=True, device_scale_factor=2)
        pm = mob.new_page(); errsm = []
        pm.on('pageerror', lambda e: errsm.append(str(e)))
        pm.goto(f'http://{LAN_IP}:8080/')
        pm.fill('#pin', PIN); pm.dispatch_event('#pin', 'input')
        pm.wait_for_selector('#app:not(.hidden)', timeout=4000)
        chk('phone: touchpad without notices', 'Touchpad' in pm.inner_text('#hint') and not pm.is_visible('#note'))
        chk('phone: relative mouse', 'relative' in pm.inner_text('#bMode'))
        cdp = mob.new_cdp_session(pm)
        bx = pm.locator('#screen').bounding_box(); X, Y = bx['x'] + bx['width'] / 2, bx['y'] + bx['height'] / 2
        def touch(kind, pts):
            cdp.send('Input.dispatchTouchEvent', {'type': kind, 'touchPoints': [{'x': x, 'y': y, 'id': i} for i, (x, y) in enumerate(pts)]})
        msgs.clear(); touch('touchStart', [(X, Y)]); touch('touchEnd', []); pm.wait_for_timeout(250)
        b = [m[1] for m in msgs if m[0] == 2]
        chk('tap = left click', 1 in b and b[-1] == 0)
        pm.wait_for_timeout(400)   # more than 300 ms since the previous tap: it is a move, not a drag
        msgs.clear(); touch('touchStart', [(X, Y)])
        for i in range(1, 11): touch('touchMove', [(X + i * 10, Y + i * 3)]); pm.wait_for_timeout(16)
        touch('touchEnd', []); pm.wait_for_timeout(200)
        mv = [m for m in msgs if m[0] == 2]
        sx = sum(((m[2] | m[3] << 8) ^ 0x8000) - 0x8000 for m in mv); sy = sum(((m[4] | m[5] << 8) ^ 0x8000) - 0x8000 for m in mv)
        chk(f'drag = mouse moves ({sx},{sy}) without clicking', sx > 100 and sy > 20 and not any(m[1] for m in mv))
        msgs.clear(); touch('touchStart', [(X, Y), (X + 40, Y)]); touch('touchEnd', []); pm.wait_for_timeout(250)
        chk('two fingers = right button', 2 in [m[1] for m in msgs if m[0] == 2])
        msgs.clear(); touch('touchStart', [(X, Y), (X + 40, Y)])
        for i in range(1, 8): touch('touchMove', [(X, Y - i * 12), (X + 40, Y - i * 12)]); pm.wait_for_timeout(16)
        touch('touchEnd', []); pm.wait_for_timeout(200)
        chk('two fingers up = scrolls down (like on the phone)', any(m[0] == 2 and m[6] == 255 for m in msgs))
        msgs.clear()
        touch('touchStart', [(X, Y)]); touch('touchEnd', []); pm.wait_for_timeout(120)
        touch('touchStart', [(X, Y)])
        for i in range(1, 9): touch('touchMove', [(X + i * 8, Y)]); pm.wait_for_timeout(16)
        touch('touchEnd', []); pm.wait_for_timeout(200)
        r2 = [m for m in msgs if m[0] == 2]
        moving = [m for m in r2 if (m[2] | m[3] << 8)]
        chk('double tap and drag: button held while moving', moving and all(m[1] == 1 for m in moving))
        chk('double tap and drag: released at the end', r2 and r2[-1][1] == 0)
        pm.wait_for_timeout(400); msgs.clear()
        touch('touchStart', [(X, Y)]); touch('touchEnd', []); pm.wait_for_timeout(120)
        touch('touchStart', [(X, Y)]); touch('touchEnd', []); pm.wait_for_timeout(250)
        presses = [m for m in msgs if m[0] == 2 and m[1] == 1]
        chk('double tap without moving = double click', len(presses) == 2 and [m for m in msgs if m[0] == 2][-1][1] == 0)
        pm.wait_for_timeout(400)
        msgs.clear(); pm.tap('#bHold'); pm.wait_for_timeout(100)
        chk('Hold click = left button pressed', any(m[0] == 2 and m[1] == 1 for m in msgs))
        pm.tap('#bRel'); pm.wait_for_timeout(100)
        # phone with the PiKVM video: pinch to zoom, tap = click on the right spot
        pm.select_option('#cam', 'pikvm')
        wait_for(lambda: pm.evaluate("document.getElementById('pimg').naturalWidth") > 0, 5)
        chk('phone: PiKVM video and absolute mouse', pm.is_visible('#pimg') and 'absolute' in pm.inner_text('#bMode'))
        bx = pm.locator('#screen').bounding_box(); X, Y = bx['x'] + bx['width'] / 2, bx['y'] + bx['height'] / 2
        touch('touchStart', [(X - 30, Y), (X + 30, Y)])
        for i in range(1, 9): touch('touchMove', [(X - 30 - i * 12, Y), (X + 30 + i * 12, Y)]); pm.wait_for_timeout(16)
        touch('touchEnd', []); pm.wait_for_timeout(300)
        touch('touchStart', [(X + 50, Y + 20)]); pm.wait_for_timeout(50)
        lc = pm.locator('#lcur').bounding_box()
        chk('phone: local cursor right under the finger', pm.is_visible('#lcur') and abs(lc['x'] + lc['width'] / 2 - (X + 50)) < 3 and abs(lc['y'] + lc['height'] / 2 - (Y + 20)) < 3)
        touch('touchEnd', []); pm.wait_for_timeout(400)
        z = int(pm.inner_text('#bZoom1').rstrip('%'))
        chk(f'phone: pinch = zoom ({z}%)', z > 200)
        msgs.clear(); touch('touchStart', [(X, Y)]); touch('touchEnd', []); pm.wait_for_timeout(250)
        a = [m for m in msgs if m[0] == 4]
        chk('phone: zoom in the centre, tap in the centre -> click in the centre', a and abs((a[-1][2] | a[-1][3] << 8) - 16384) < 600 and 1 in [m[1] for m in a])
        msgs.clear(); touch('touchStart', [(X, Y), (X + 40, Y)])
        for i in range(1, 8): touch('touchMove', [(X + i * 10, Y), (X + 40 + i * 10, Y)]); pm.wait_for_timeout(16)
        touch('touchEnd', []); pm.wait_for_timeout(250)
        chk('phone: two fingers while zoomed = pan the picture, no click', 'translate(' in pm.evaluate("document.getElementById('pimg').style.transform") and not any(m[1] for m in msgs if m[0] in (2, 4)))
        pm.select_option('#cam', '')
        chk('phone: no JavaScript errors', not errsm)
        pm.screenshot(path='/tmp/cardkvm-phone.png')
    pg.screenshot(path='/tmp/cardkvm-web.png')

    # Cardputer battery in the header, warning when low, notice when the Pi was shut down
    chk('battery shown', wait_for(lambda: pg.inner_text('#bat') == 'Bat 80%', 3))
    BAT[0] = '15'
    chk('low battery: warning', wait_for(lambda: 'battery low (15%)' in pg.inner_text('#badge'), 3))
    BAT[1] = '1'
    chk('Pi shut down: notice', wait_for(lambda: 'Pi shut down' in pg.inner_text('#badge'), 3))
    BAT[0], BAT[1] = '80', '0'

    # dead link: the Cardputer stops answering on the open socket -> the page notices and reconnects
    n0 = len(logins); SILENCE_BEFORE[0] = time.time()
    # (other pages of the test reconnect too: look at this page's own connection)
    chk('dead link: the page opens a new connection and logs in again',
        wait_for(lambda: pg.evaluate('wsT0') > SILENCE_BEFORE[0] * 1000 and pg.evaluate('authed'), 15) and len(logins) > n0)
    chk('dead link: link back on', 'on' in (pg.get_attribute('#dWs', 'class') or ''))
    msgs.clear(); pg.click('button[data-k="Escape"]'); pg.wait_for_timeout(300)
    chk('dead link: keys reach the Cardputer again', [1, KM['Escape'], 1] in msgs)

    # Pi terminal: real shell inside the page
    chk('Terminal button (Pi IP and code known)', pg.is_visible('#bTerm'))
    pg.click('#bTerm')
    fr = pg.frame_locator('#termFrame')
    fr.locator('.xterm-helper-textarea').wait_for(state='attached', timeout=5000)
    pg.wait_for_timeout(800)
    fr.locator('.xterm-helper-textarea').focus()
    pg.keyboard.type('echo ciao$((40+2)); tput cols\n', delay=5)
    tframe = [f for f in pg.frames if '/term' in f.url][0]
    chk('terminal: command run on the Pi', wait_for(lambda: 'ciao42' in tframe.evaluate("document.querySelector('.xterm-rows').innerText"), 5))
    cols = tframe.evaluate("term.cols")
    rows_txt = tframe.evaluate("document.querySelector('.xterm-rows').innerText")
    chk(f'terminal: the shell knows the width ({cols} columns)', str(cols) in rows_txt.split('ciao42', 1)[-1])
    pg.screenshot(path='/tmp/cardkvm-term.png')
    pg.click('#termClose')
    chk('terminal: closing the panel ends the shell', wait_for(lambda: subprocess.run("pgrep -f 'bash -l' -P %d" % VIDEO.pid, shell=True, capture_output=True).returncode != 0, 4))
    import urllib.request, urllib.error
    def code(u):
        try: return urllib.request.build_opener(urllib.request.ProxyHandler({})).open(u, timeout=3).status
        except urllib.error.HTTPError as e: return e.code
    chk('terminal: no code -> 403', code('http://127.0.0.1:8099/term?t=no') == 403 and code('http://127.0.0.1:8099/termws?t=no') == 403)

    # network: scan, open network that fails, password network that works -> the page moves to the new address
    pg.click('#bNet')
    chk('Network panel: hotspot status', wait_for(lambda: 'CardKVM-TEST' in pg.inner_text('#netNow'), 3))
    pg.click('#netScan')
    chk('network scan: list with safe names (no HTML)', wait_for(lambda: pg.locator('#netList button').count() == 2, 3) and 'Home <Net>' in pg.inner_text('#netList'))
    pg.locator('#netList button', has_text='Guests').click()
    chk('open network: no password', not pg.is_visible('#netPass'))
    pg.click('#netGo')
    chk('failing network: message', wait_for(lambda: 'Not connected' in pg.inner_text('#netMsg') and 'network not found' in pg.inner_text('#netMsg'), 3))
    pg.locator('#netList button', has_text='Home').click()
    chk('saved network: can be left empty', 'saved' in pg.get_attribute('#netPass', 'placeholder'))
    pg.fill('#netPass', 'short'); pg.click('#netGo')
    chk('password too short: not sent', 'at least 8' in pg.inner_text('#netMsg') and not any(c.startswith('WIFI-JOIN') and 'Home' in c for c in wifi_cmds))
    pg.fill('#netPass', 'pass word"1'); pg.click('#netGo')
    chk('command to the Cardputer with name and password', wait_for(lambda: 'WIFI-JOIN\nHome <Net>\npass word"1' in wifi_cmds, 3))
    def href():
        try: return pg.evaluate('location.href')
        except Exception: return ''
    moved = wait_for(lambda: href().startswith('http://127.0.0.2/'), 10)
    chk('moves to the new address with the PIN', moved)
    pg.wait_for_selector('#app:not(.hidden)', timeout=5000)
    chk('at the new address it logs in by itself and removes the PIN from the URL', '#' not in href() and pg.evaluate("localStorage.getItem('cardkvm-pin')") == PIN)
    chk('no JavaScript errors (network and terminal)', not errors)

    br.close()

VIDEO.terminate()
print(f'{ok}/{tot}')
sys.exit(0 if ok == tot else 1)
