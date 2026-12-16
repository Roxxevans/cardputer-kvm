// C wrapper for the Python unit test (ctypes)
#include "../src/dhcpcore.h"
#include <string.h>
extern "C" {
DhcpCore *dc_new(int lo, int hi) { auto *d = new DhcpCore(); d->poolLo = lo; d->poolHi = hi; return d; }
int dc_handle(DhcpCore *d, const uint8_t *in, int len, uint8_t *out, int max, uint32_t now) { return d->handle(in, len, out, max, now); }
int dc_reserve(DhcpCore *d, const uint8_t *mac, int ip) { return d->reserve(mac, ip, "x"); }
int dc_unreserve(DhcpCore *d, const uint8_t *mac) { return d->unreserve(mac); }
int dc_lease_ip(DhcpCore *d, const uint8_t *mac, uint32_t now) { auto *l = d->leaseByMac(mac, now); return l ? l->ip : 0; }
const char *dc_lease_name(DhcpCore *d, const uint8_t *mac, uint32_t now) { auto *l = d->leaseByMac(mac, now); return l ? l->name : ""; }
}
