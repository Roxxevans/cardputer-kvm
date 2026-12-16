# Tests for the Cardputer DHCP server (src/dhcpcore.*):
#  1) packet-level checks with scapy (ctypes on the core)
#  2) real clients (busybox udhcpc and ISC dhclient) in network namespaces against tests/dhcp_host.cpp
# Needs root, iproute2, udhcpc, dhclient, scapy. Build:
#   g++ -O2 -shared -fPIC -o /tmp/libdhcpcore.so tests/dhcp_capi.cpp src/dhcpcore.cpp
#   g++ -O2 -o /tmp/dhcp_host tests/dhcp_host.cpp src/dhcpcore.cpp
import ctypes, os, subprocess, time, re
from scapy.all import BOOTP, DHCP, raw
ok = tot = 0
def chk(n, c):
    global ok, tot; tot += 1; ok += bool(c); print(('OK  ' if c else 'FAIL'), n)

L = ctypes.CDLL('/tmp/libdhcpcore.so')
L.dc_new.restype = ctypes.c_void_p; L.dc_lease_name.restype = ctypes.c_char_p
for f in ('dc_handle', 'dc_reserve', 'dc_unreserve', 'dc_lease_ip', 'dc_lease_name'):
    getattr(L, f).argtypes = None
def mk(lo=2, hi=100): return ctypes.c_void_p(L.dc_new(lo, hi))
def macb(i): return bytes([0x02, 0, 0, 0, 0, i])
T = [1000]
def send(d, mac, typ, req=None, srv=None, ciaddr='0.0.0.0', name=None, now=None):
    opts = [('message-type', typ)]
    if req: opts.append(('requested_addr', req))
    if srv: opts.append(('server_id', srv))
    if name: opts.append(('hostname', name))
    opts.append('end')
    p = raw(BOOTP(op=1, chaddr=mac + b'\0' * 10, xid=0x1234, ciaddr=ciaddr, flags=0x8000) / DHCP(options=opts))
    out = ctypes.create_string_buffer(600)
    n = L.dc_handle(d, p, len(p), out, 600, ctypes.c_uint32(now if now is not None else T[0]))
    if n <= 0: return None
    r = BOOTP(out.raw[:n])
    o = {k: v for k, *v in [x if isinstance(x, tuple) else (x,) for x in r[DHCP].options] if k not in ('end', 'pad')}
    o = {k: (v[0] if len(v) == 1 else v) for k, v in o.items()}
    return r, o
MT = {2: 'offer', 5: 'ack', 6: 'nak'}

d = mk()
r, o = send(d, macb(1), 'discover', name='pikvm')
chk('DISCOVER -> OFFER .2 with mask, router, DNS, lease time, server id', o['message-type'] == 2 and r.yiaddr == '192.168.4.2'
    and o['subnet_mask'] == '255.255.255.0' and o['router'] == '192.168.4.1' and o['name_server'] == '192.168.4.1'
    and o['lease_time'] == 7200 and o['server_id'] == '192.168.4.1' and len(raw(r)) >= 300)
chk('reply with the same xid, chaddr and broadcast flag', r.xid == 0x1234 and r.chaddr[:6] == macb(1) and r.flags == 0x8000)
r, o = send(d, macb(1), 'request', req='192.168.4.2', srv='192.168.4.1', name='pikvm')
chk('REQUEST -> ACK', o['message-type'] == 5 and r.yiaddr == '192.168.4.2')
chk('device name stored (option 12)', L.dc_lease_name(d, macb(1), T[0]) == b'pikvm')
r, o = send(d, macb(2), 'discover')
chk('second device -> .3', r.yiaddr == '192.168.4.3')
r, o = send(d, macb(2), 'request', req='192.168.4.2', srv='192.168.4.1')
chk('asks for somebody else\'s IP -> NAK', o['message-type'] == 6 and r.yiaddr == '0.0.0.0')
r, o = send(d, macb(2), 'request', req='192.168.4.3', srv='192.168.4.1')
chk('asks for its own -> ACK', o['message-type'] == 5)
chk('REQUEST for another server: ignored', send(d, macb(3), 'request', req='192.168.4.9', srv='192.168.4.77') is None)
r, o = send(d, macb(2), 'request', ciaddr='192.168.4.3')
chk('renewal (ciaddr, no options) -> ACK', o['message-type'] == 5 and r.yiaddr == '192.168.4.3')
chk('renewal from another network without server id: ignored', send(d, macb(4), 'request', req='10.0.0.5') is None)
r, o = send(d, macb(1), 'discover')
chk('the same device gets the same IP again', r.yiaddr == '192.168.4.2')
r, o = send(d, macb(5), 'discover', req='192.168.4.40')
chk('requested IP is free: granted', r.yiaddr == '192.168.4.40')
r, o = send(d, macb(6), 'discover', req='192.168.4.200')
chk('requested IP outside the pool: first free one given', r.yiaddr == '192.168.4.4')
# reservations
chk('reservation .50 for the second device', L.dc_reserve(d, macb(2), 50) == 1)
r, o = send(d, macb(2), 'request', ciaddr='192.168.4.3')
chk('with the reservation the old IP gets NAK', o['message-type'] == 6)
r, o = send(d, macb(2), 'discover')
chk('...and the new DISCOVER gets .50', r.yiaddr == '192.168.4.50')
send(d, macb(2), 'request', req='192.168.4.50', srv='192.168.4.1')
chk('lease .50 recorded', L.dc_lease_ip(d, macb(2), T[0]) == 50)
r, o = send(d, macb(7), 'discover', req='192.168.4.50')
chk('reserved IP is not given to others', r.yiaddr != '192.168.4.50')
chk('reservation of the Cardputer\'s IP refused', L.dc_reserve(d, macb(7), 1) == 0)
chk('reservation .2 (in use by the first) for the seventh', L.dc_reserve(d, macb(7), 2) == 1)
r, o = send(d, macb(1), 'request', ciaddr='192.168.4.2')
chk('the first loses .2 on renewal (NAK)', o['message-type'] == 6)
r, o = send(d, macb(1), 'discover')
chk('...and gets another IP', r.yiaddr not in ('192.168.4.2', '192.168.4.50', '0.0.0.0'))
chk('remove reservation', L.dc_unreserve(d, macb(2)) == 1 and L.dc_unreserve(d, macb(2)) == 0)
# at most 8 reservations
d2 = mk()
chk('at most 8 reservations', all(L.dc_reserve(d2, macb(10 + i), 10 + i) for i in range(8)) and L.dc_reserve(d2, macb(30), 30) == 0)
chk('reserving the same MAC again replaces it', L.dc_reserve(d2, macb(10), 60) == 1)
# DECLINE, RELEASE, INFORM
d3 = mk()
send(d3, macb(1), 'discover'); send(d3, macb(1), 'request', req='192.168.4.2', srv='192.168.4.1')
send(d3, macb(1), 'decline', req='192.168.4.2', srv='192.168.4.1')
r, o = send(d3, macb(1), 'discover')
chk('DECLINE: that IP is not handed out for a while', r.yiaddr == '192.168.4.3')
send(d3, macb(1), 'request', req='192.168.4.3', srv='192.168.4.1'); send(d3, macb(1), 'release', srv='192.168.4.1', ciaddr='192.168.4.3')
chk('RELEASE: lease closed', L.dc_lease_ip(d3, macb(1), T[0]) == 0)
r, o = send(d3, macb(1), 'discover')
chk('after RELEASE it gets the same IP back', r.yiaddr == '192.168.4.3')
r, o = send(d3, macb(9), 'inform', ciaddr='192.168.4.77')
chk('INFORM -> ACK without IP and lease time', o['message-type'] == 5 and r.yiaddr == '0.0.0.0' and 'lease_time' not in o and o['router'] == '192.168.4.1')
# full pool, expiry
d4 = mk(2, 4)
for i in range(3):
    send(d4, macb(i), 'discover'); send(d4, macb(i), 'request', req=f'192.168.4.{2 + i}', srv='192.168.4.1')
chk('full pool: no offer', send(d4, macb(20), 'discover') is None)
r, o = send(d4, macb(20), 'discover', now=T[0] + 8000)
chk('after expiry the IP is free again', r is not None and r.yiaddr in ('192.168.4.2', '192.168.4.3', '192.168.4.4'))
d5 = mk(2, 2)
send(d5, macb(1), 'discover')
chk('an unconfirmed offer holds the IP...', send(d5, macb(2), 'discover', now=T[0] + 30) is None)
r, o = send(d5, macb(2), 'discover', now=T[0] + 120)
chk('...but expires after a minute', r and r.yiaddr == '192.168.4.2')
chk('broken or reply packets ignored', L.dc_handle(d5, b'\x02' * 300, 300, ctypes.create_string_buffer(600), 600, 0) == 0
    and L.dc_handle(d5, b'\x01\x01\x06' + b'\0' * 100, 103, ctypes.create_string_buffer(600), 600, 0) == 0)

# ---- real clients ----
def sh(c, check=True): return subprocess.run(c, shell=True, capture_output=True, text=True, check=check)
for ns in ('dsrv', 'dc1', 'dc2'): sh(f'ip netns del {ns}', False)
sh('rm -f /tmp/dhclient.dc*.leases /tmp/dhclient.dc*.pid /tmp/udhcpc.e0.*', False)
sh('ip netns add dsrv && ip netns exec dsrv ip link add br0 type bridge && ip netns exec dsrv ip addr add 192.168.4.1/24 dev br0 && ip netns exec dsrv ip link set br0 up && ip netns exec dsrv ip link set lo up')
for i in (1, 2):
    sh(f'ip netns add dc{i} && ip link add e0 netns dc{i} address 02:aa:00:00:00:0{i} type veth peer name p{i} netns dsrv'
       f' && ip netns exec dsrv ip link set p{i} master br0 && ip netns exec dsrv ip link set p{i} up && ip netns exec dc{i} ip link set e0 up && ip netns exec dc{i} ip link set lo up')
srv = subprocess.Popen(['ip', 'netns', 'exec', 'dsrv', '/tmp/dhcp_host', 'br0'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
assert srv.stdout.readline().strip() == 'ready'
def cmd(c):
    srv.stdin.write(c + '\n'); srv.stdin.flush(); out = []
    while True:
        l = srv.stdout.readline().strip()
        if l.startswith('reply'): continue
        out.append(l)
        if l in ('end', 'res ok', 'res fail', 'unres ok', 'unres fail'): return out
SCRIPT = '/tmp/udhcpc.sh'
open(SCRIPT, 'w').write('#!/bin/sh\ncase "$1" in bound|renew) ip addr flush dev $interface; ip addr add $ip/$mask dev $interface; echo "$ip $router $dns" > /tmp/udhcpc.$interface.$(basename $(ip netns identify $$) 2>/dev/null).out;; esac\n')
os.chmod(SCRIPT, 0o755)
def udhcpc(ns, extra=''):
    r = sh(f'ip netns exec {ns} udhcpc -i e0 -n -q -f -t 4 -T 1 -A 1 -x hostname:pikvm -s {SCRIPT} {extra}', False)
    return re.findall(r'lease of (\S+) obtained', r.stdout + r.stderr)
def ipof(ns): return re.findall(r'inet (192\.168\.4\.\d+)/24', sh(f'ip netns exec {ns} ip -4 addr show e0').stdout)
def dhclient(ns, release=False):
    lf = f'/tmp/dhclient.{ns}.leases'
    if release: sh(f'ip netns exec {ns} dhclient -r -lf {lf} -pf /tmp/dhclient.{ns}.pid e0', False)
    sh(f'ip netns exec {ns} dhclient -1 -v -lf {lf} -pf /tmp/dhclient.{ns}.pid e0', False)
    ips = ipof(ns); sh(f'ip netns exec {ns} dhclient -x -pf /tmp/dhclient.{ns}.pid e0', False); return ips
try:
    got = udhcpc('dc1')
    chk('udhcpc (busybox) gets 192.168.4.2', got == ['192.168.4.2'] and ipof('dc1') == ['192.168.4.2'])
    chk('udhcpc gets router and DNS = Cardputer', open('/tmp/udhcpc.e0.dc1.out').read().split() == ['192.168.4.2', '192.168.4.1', '192.168.4.1'])
    ips = dhclient('dc2')
    chk('dhclient (ISC) gets 192.168.4.3', ips == ['192.168.4.3'])
    dump = cmd('dump')
    chk('table: name "pikvm" for the first, two confirmed leases', any('ip=2 acked=1' in l and 'name=pikvm' in l for l in dump) and any('ip=3 acked=1' in l for l in dump))
    chk('reservation .50 for the second', cmd('res 02:aa:00:00:00:02 50') == ['res ok'])
    ips = dhclient('dc2')    # INIT-REBOOT: asks for .3 -> NAK -> DISCOVER -> .50
    chk('dhclient moves to .50 after the reservation', ips == ['192.168.4.50'])
    chk('reservation .20 for the first', cmd('res 02:aa:00:00:00:01 20') == ['res ok'])
    got = udhcpc('dc1', '-r 192.168.4.2')
    chk('udhcpc asking for the old .2 gets .20', got and got[-1] == '192.168.4.20')
    srv.stdin.write('unres 02:aa:00:00:00:01\n'); srv.stdin.flush()
    while srv.stdout.readline().strip() not in ('unres ok', 'unres fail'): pass
    got = udhcpc('dc1', '-r 192.168.4.20')
    chk('reservation removed: it keeps its IP .20 (free)', got and got[-1] == '192.168.4.20')
finally:
    srv.terminate()
    for ns in ('dsrv', 'dc1', 'dc2'): sh(f'ip netns del {ns}', False)
print(f'{ok}/{tot}')
