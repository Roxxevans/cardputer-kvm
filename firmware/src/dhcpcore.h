// DHCP server for the Cardputer hotspot, with reservations (MAC -> fixed IP).
// Logic only: incoming packet -> reply. No networking here, so it can be tested on a PC too.
// /24 network: addresses are given by their last number (192.168.4.<n>).
#pragma once
#include <stdint.h>
#include <stddef.h>

struct DhcpLease {
    bool used = false;
    uint8_t mac[6] = {0};
    uint8_t ip = 0;            // last number of the address
    bool acked = false;        // false = only offered
    uint32_t expires = 0;      // seconds (caller's clock)
    char name[24] = {0};       // name sent by the device (option 12)
};

struct DhcpReservation {
    uint8_t mac[6];
    uint8_t ip;
    char name[20];
};

class DhcpCore {
public:
    static const int MAX_LEASES = 16;
    static const int MAX_RES = 8;

    uint8_t net[3] = {192, 168, 4};
    uint8_t self = 1;              // the Cardputer's address
    uint8_t poolLo = 2, poolHi = 100;
    uint32_t leaseSec = 7200;
    bool offerGateway = true;      // router and DNS = Cardputer (like the built-in DHCP server)

    DhcpLease leases[MAX_LEASES];
    DhcpReservation res[MAX_RES];
    int nres = 0;

    // Handles a packet received on port 67. Returns the reply length
    // (to broadcast to port 68), 0 if there is nothing to answer.
    int handle(const uint8_t *in, int len, uint8_t *out, int outMax, uint32_t now);

    const DhcpLease *leaseByMac(const uint8_t mac[6], uint32_t now) const;
    const DhcpLease *lastLease(const uint8_t mac[6]) const;   // even if expired (the last IP given)
    const DhcpLease *leaseByIp(uint8_t ip, uint32_t now) const;
    const DhcpReservation *resByMac(const uint8_t mac[6]) const;
    const DhcpReservation *resByIp(uint8_t ip) const;

    // Reservation: a MAC always gets that IP. Removes conflicting ones (same MAC or same IP).
    // False if the IP is invalid or no reservation slots are left.
    bool reserve(const uint8_t mac[6], uint8_t ip, const char *name);
    bool unreserve(const uint8_t mac[6]);
    void forget(const uint8_t mac[6]);   // forget the lease (e.g. device disconnected by hand)

private:
    DhcpLease *findLease(const uint8_t mac[6]);
    bool ipFree(uint8_t ip, const uint8_t mac[6], uint32_t now) const;
    uint8_t pickIp(const uint8_t mac[6], uint8_t wanted, uint32_t now) const;
    DhcpLease *store(const uint8_t mac[6], uint8_t ip, bool acked, uint32_t now, const char *name);
};
