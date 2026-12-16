// Host harness: DhcpCore on a real UDP socket (port 67) for tests with real DHCP clients.
// stdin commands: "res <mac> <ip>", "unres <mac>", "dump"
#include "../src/dhcpcore.h"
#include <arpa/inet.h>
#include <net/if.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
static bool parseMac(const char *s, uint8_t m[6]) {
    unsigned v[6];
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return false;
    for (int i = 0; i < 6; i++) m[i] = v[i];
    return true;
}
static uint32_t now() { return (uint32_t)time(nullptr); }
int main(int argc, char **argv) {
    DhcpCore d;
    if (argc > 2) d.leaseSec = atoi(argv[2]);
    int s = socket(AF_INET, SOCK_DGRAM, 0), one = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (argc > 1) setsockopt(s, SOL_SOCKET, SO_BINDTODEVICE, argv[1], strlen(argv[1]));
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(67);
    if (bind(s, (sockaddr *)&a, sizeof(a))) { perror("bind"); return 1; }
    setvbuf(stdout, nullptr, _IONBF, 0);
    printf("ready\n");
    pollfd p[2] = {{s, POLLIN, 0}, {0, POLLIN, 0}};
    uint8_t in[1500], out[600];
    char line[200];
    while (poll(p, 2, -1) >= 0) {
        if (p[0].revents & POLLIN) {
            int n = recv(s, in, sizeof(in), 0);
            int r = d.handle(in, n, out, sizeof(out), now());
            if (r > 0) {
                sockaddr_in b{}; b.sin_family = AF_INET; b.sin_port = htons(68); b.sin_addr.s_addr = INADDR_BROADCAST;
                sendto(s, out, r, 0, (sockaddr *)&b, sizeof(b));
                int t = 0;
                for (int i = 240; i < r && out[i] != 255; i += 2 + out[i + 1]) if (out[i] == 53) t = out[i + 2];
                printf("reply %s ip=%d mac=%02x:%02x:%02x:%02x:%02x:%02x\n", t == 2 ? "OFFER" : t == 5 ? "ACK" : t == 6 ? "NAK" : "?",
                       out[19], out[28], out[29], out[30], out[31], out[32], out[33]);
            }
        }
        if (p[1].revents & (POLLIN | POLLHUP)) {
            if (!fgets(line, sizeof(line), stdin)) break;
            char cmd[16], ms[40]; int ip = 0; uint8_t m[6];
            int k = sscanf(line, "%15s %39s %d", cmd, ms, &ip);
            if (k >= 2 && !strcmp(cmd, "res") && parseMac(ms, m)) printf("res %s\n", d.reserve(m, ip, "test") ? "ok" : "fail");
            else if (k >= 2 && !strcmp(cmd, "unres") && parseMac(ms, m)) printf("unres %s\n", d.unreserve(m) ? "ok" : "fail");
            else if (!strcmp(cmd, "dump")) {
                for (auto &l : d.leases) if (l.used)
                    printf("lease ip=%d acked=%d ttl=%d name=%s mac=%02x:%02x:%02x:%02x:%02x:%02x\n", l.ip, l.acked, (int)(l.expires - now()), l.name,
                           l.mac[0], l.mac[1], l.mac[2], l.mac[3], l.mac[4], l.mac[5]);
                printf("end\n");
            }
        }
    }
}
