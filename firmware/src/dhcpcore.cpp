#include "dhcpcore.h"
#include <string.h>

// message types (option 53)
enum { DISCOVER = 1, OFFER = 2, REQUEST = 3, DECLINE = 4, ACK = 5, NAK = 6, RELEASE = 7, INFORM = 8 };

static const uint8_t COOKIE[4] = {99, 130, 83, 99};
static const int OPT_START = 240;   // 236 bytes of BOOTP + 4 of cookie

static bool sameMac(const uint8_t *a, const uint8_t *b) { return memcmp(a, b, 6) == 0; }

DhcpLease *DhcpCore::findLease(const uint8_t mac[6]) {
    for (auto &l : leases) if (l.used && sameMac(l.mac, mac)) return &l;
    return nullptr;
}

const DhcpLease *DhcpCore::leaseByMac(const uint8_t mac[6], uint32_t now) const {
    for (auto &l : leases)
        if (l.used && sameMac(l.mac, mac) && (int32_t)(l.expires - now) > 0) return &l;
    return nullptr;
}

const DhcpLease *DhcpCore::lastLease(const uint8_t mac[6]) const {
    for (auto &l : leases) if (l.used && sameMac(l.mac, mac)) return &l;
    return nullptr;
}

const DhcpLease *DhcpCore::leaseByIp(uint8_t ip, uint32_t now) const {
    for (auto &l : leases)
        if (l.used && l.ip == ip && (int32_t)(l.expires - now) > 0) return &l;
    return nullptr;
}

const DhcpReservation *DhcpCore::resByMac(const uint8_t mac[6]) const {
    for (int i = 0; i < nres; i++) if (sameMac(res[i].mac, mac)) return &res[i];
    return nullptr;
}

const DhcpReservation *DhcpCore::resByIp(uint8_t ip) const {
    for (int i = 0; i < nres; i++) if (res[i].ip == ip) return &res[i];
    return nullptr;
}

bool DhcpCore::reserve(const uint8_t mac[6], uint8_t ip, const char *name) {
    if (ip < 2 || ip > 254 || ip == self) return false;
    // drop reservations with the same MAC or the same IP
    for (int i = 0; i < nres;) {
        if (sameMac(res[i].mac, mac) || res[i].ip == ip) { res[i] = res[--nres]; continue; }
        i++;
    }
    if (nres >= MAX_RES) return false;
    DhcpReservation &r = res[nres++];
    memcpy(r.mac, mac, 6);
    r.ip = ip;
    memset(r.name, 0, sizeof(r.name));
    if (name) strncpy(r.name, name, sizeof(r.name) - 1);
    // another device holding that IP loses it at its next renewal (gets a NAK)
    for (auto &l : leases)
        if (l.used && l.ip == ip && !sameMac(l.mac, mac)) l.used = false;
    return true;
}

bool DhcpCore::unreserve(const uint8_t mac[6]) {
    for (int i = 0; i < nres; i++)
        if (sameMac(res[i].mac, mac)) { res[i] = res[--nres]; return true; }
    return false;
}

void DhcpCore::forget(const uint8_t mac[6]) {
    if (DhcpLease *l = findLease(mac)) l->used = false;
}

// can this IP be given to this MAC?
bool DhcpCore::ipFree(uint8_t ip, const uint8_t mac[6], uint32_t now) const {
    if (ip < 2 || ip > 254 || ip == self) return false;
    const DhcpReservation *r = resByIp(ip);
    if (r && !sameMac(r->mac, mac)) return false;
    const DhcpLease *l = leaseByIp(ip, now);
    if (l && !sameMac(l->mac, mac)) return false;
    return true;
}

uint8_t DhcpCore::pickIp(const uint8_t mac[6], uint8_t wanted, uint32_t now) const {
    if (const DhcpReservation *r = resByMac(mac)) return r->ip;
    for (auto &l : leases)                    // the same as before, even if expired, if still free
        if (l.used && sameMac(l.mac, mac) && ipFree(l.ip, mac, now) && l.ip >= poolLo && l.ip <= poolHi) return l.ip;
    if (wanted >= poolLo && wanted <= poolHi && ipFree(wanted, mac, now)) return wanted;
    for (int ip = poolLo; ip <= poolHi; ip++) {
        if (!ipFree(ip, mac, now)) continue;
        bool old = false;                     // avoid reusing someone else's expired IP right away
        for (auto &l : leases) if (l.used && l.ip == ip && !sameMac(l.mac, mac)) old = true;
        if (!old) return ip;
    }
    for (int ip = poolLo; ip <= poolHi; ip++) if (ipFree(ip, mac, now)) return ip;
    return 0;
}

DhcpLease *DhcpCore::store(const uint8_t mac[6], uint8_t ip, bool acked, uint32_t now, const char *name) {
    DhcpLease *l = findLease(mac);
    if (!l) {
        for (auto &x : leases) if (!x.used) { l = &x; break; }
    }
    if (!l) {                                 // full: replace the one expired the longest
        l = &leases[0];
        for (auto &x : leases) if ((int32_t)(x.expires - l->expires) < 0) l = &x;
    }
    // an old (expired) lease of another device on the same IP is no longer needed
    for (auto &x : leases) if (&x != l && x.used && x.ip == ip) x.used = false;
    bool same = l->used && sameMac(l->mac, mac);
    // a DISCOVER does not shorten a valid lease on the same IP
    bool keep = same && l->acked && l->ip == ip && (int32_t)(l->expires - now) > 0;
    uint32_t oldExp = l->expires;
    l->used = true;
    memcpy(l->mac, mac, 6);
    l->ip = ip;
    l->acked = acked || keep;
    l->expires = acked ? now + leaseSec : (keep ? oldExp : now + 60);
    if (name && *name) {
        memset(l->name, 0, sizeof(l->name));
        strncpy(l->name, name, sizeof(l->name) - 1);
    } else if (!same) {
        memset(l->name, 0, sizeof(l->name));
    }
    return l;
}

int DhcpCore::handle(const uint8_t *in, int len, uint8_t *out, int outMax, uint32_t now) {
    if (len < OPT_START + 4 || outMax < 300) return 0;
    if (in[0] != 1 || in[1] != 1 || in[2] != 6) return 0;      // BOOTREQUEST, Ethernet, MAC 6 byte
    if (memcmp(in + 236, COOKIE, 4) != 0) return 0;

    // options
    int type = 0;
    uint8_t reqIp[4] = {0}, srvId[4] = {0};
    bool hasReq = false, hasSrv = false;
    char name[24] = {0};
    for (int i = OPT_START; i < len;) {
        uint8_t o = in[i];
        if (o == 255) break;
        if (o == 0) { i++; continue; }
        if (i + 1 >= len) break;
        uint8_t ol = in[i + 1];
        if (i + 2 + ol > len) break;
        const uint8_t *v = in + i + 2;
        if (o == 53 && ol >= 1) type = v[0];
        else if (o == 50 && ol == 4) { memcpy(reqIp, v, 4); hasReq = true; }
        else if (o == 54 && ol == 4) { memcpy(srvId, v, 4); hasSrv = true; }
        else if (o == 12 && ol > 0) {
            int n = ol < (int)sizeof(name) - 1 ? ol : (int)sizeof(name) - 1;
            for (int k = 0; k < n; k++) name[k] = (v[k] >= 32 && v[k] < 127) ? (char)v[k] : '?';
        }
        i += 2 + ol;
    }
    if (!type) return 0;

    const uint8_t *mac = in + 28;
    const uint8_t *ciaddr = in + 12;
    bool inNet = true;
    uint8_t me[4] = {net[0], net[1], net[2], self};

    int reply = 0;
    uint8_t yi = 0;

    switch (type) {
        case DISCOVER: {
            uint8_t want = (hasReq && memcmp(reqIp, net, 3) == 0) ? reqIp[3] : 0;
            yi = pickIp(mac, want, now);
            if (!yi) return 0;                                // pool full
            store(mac, yi, false, now, name);
            reply = OFFER;
            break;
        }
        case REQUEST: {
            if (hasSrv && memcmp(srvId, me, 4) != 0) {        // it chose another server
                if (DhcpLease *l = findLease(mac)) if (!l->acked) l->used = false;
                return 0;
            }
            const uint8_t *ask = hasReq ? reqIp : ciaddr;
            if (!hasReq && memcmp(ciaddr, "\0\0\0\0", 4) == 0) return 0;
            inNet = memcmp(ask, net, 3) == 0;
            uint8_t should = pickIp(mac, inNet ? ask[3] : 0, now);
            if (inNet && should && ask[3] == should) {
                yi = should;
                store(mac, yi, true, now, name);
                reply = ACK;
            } else {
                // no server id (renew/reboot) and an IP from another network: not our business
                if (!hasSrv && !inNet) return 0;
                reply = NAK;
            }
            break;
        }
        case RELEASE:
            if (DhcpLease *l = findLease(mac)) l->expires = now;   // kept as that MAC's "last IP"
            return 0;
        case DECLINE:
            // the IP is already in use by someone: block it with a fake lease for a while
            if (hasReq && memcmp(reqIp, net, 3) == 0) {
                static const uint8_t BAD[6] = {0, 0, 0, 0, 0, 0};
                if (DhcpLease *l = findLease(mac)) l->used = false;
                DhcpLease *b = store(BAD, reqIp[3], true, now, "(in use)");
                b->expires = now + 600;
            }
            return 0;
        case INFORM:
            reply = ACK;
            break;
        default:
            return 0;
    }

    // BOOTP reply
    memset(out, 0, OPT_START);
    out[0] = 2;  out[1] = 1;  out[2] = 6;  out[3] = 0;
    memcpy(out + 4, in + 4, 4);            // xid
    memcpy(out + 10, in + 10, 2);          // flags
    if (type == INFORM) memcpy(out + 12, ciaddr, 4);
    if (yi) { out[16] = net[0]; out[17] = net[1]; out[18] = net[2]; out[19] = yi; }
    if (reply != NAK) memcpy(out + 20, me, 4);                     // siaddr
    memcpy(out + 24, in + 24, 4);          // giaddr
    memcpy(out + 28, in + 28, 16);         // chaddr
    memcpy(out + 236, COOKIE, 4);
    int p = OPT_START;
    auto opt = [&](uint8_t code, const uint8_t *v, uint8_t n) {
        out[p++] = code; out[p++] = n; memcpy(out + p, v, n); p += n;
    };
    uint8_t t = (uint8_t)reply;
    opt(53, &t, 1);
    opt(54, me, 4);
    if (reply != NAK) {
        if (type != INFORM) {
            uint8_t lt[4] = {(uint8_t)(leaseSec >> 24), (uint8_t)(leaseSec >> 16), (uint8_t)(leaseSec >> 8), (uint8_t)leaseSec};
            opt(51, lt, 4);
            uint32_t t1 = leaseSec / 2, t2 = leaseSec / 8 * 7;
            uint8_t a[4] = {(uint8_t)(t1 >> 24), (uint8_t)(t1 >> 16), (uint8_t)(t1 >> 8), (uint8_t)t1};
            uint8_t b[4] = {(uint8_t)(t2 >> 24), (uint8_t)(t2 >> 16), (uint8_t)(t2 >> 8), (uint8_t)t2};
            opt(58, a, 4);
            opt(59, b, 4);
        }
        static const uint8_t MASK[4] = {255, 255, 255, 0};
        opt(1, MASK, 4);
        uint8_t bc[4] = {net[0], net[1], net[2], 255};
        opt(28, bc, 4);
        if (offerGateway) {
            opt(3, me, 4);
            opt(6, me, 4);
        }
    }
    out[p++] = 255;
    while (p < 300) out[p++] = 0;          // some clients want at least 300 bytes
    return p;
}
