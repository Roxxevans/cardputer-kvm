// Minimal host stand-ins for the Arduino/ESP32 pieces used by the preview task.
#pragma once
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <chrono>
#include <mutex>
#include <thread>
static uint32_t millis() { using namespace std::chrono; static auto t0 = steady_clock::now(); return duration_cast<milliseconds>(steady_clock::now() - t0).count(); }
#define pdMS_TO_TICKS(x) (x)
static void vTaskDelay(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
typedef std::mutex *SemaphoreHandle_t; typedef void *TaskHandle_t;
typedef struct { int x; } StaticSemaphore_t; typedef uint8_t StackType_t; typedef struct { int x; } StaticTask_t;
#define portMAX_DELAY 0
static void xSemaphoreTake(SemaphoreHandle_t m, int) { m->lock(); }
static void xSemaphoreGive(SemaphoreHandle_t m) { m->unlock(); }
struct Canvas { int width() { return 240; } int height() { return 135; } } canvas;
static volatile uint16_t lastAbsX = 16384, lastAbsY = 16384; static volatile uint32_t lastAbsMs = 0;
class WiFiClient {
    int fd = -1; unsigned char buf[4096]; int bl = 0, bp = 0;
    bool fill() {
        if (bp < bl) return true; if (fd < 0) return false;
        pollfd p{fd, POLLIN, 0}; if (poll(&p, 1, 0) <= 0) return false;
        int n = ::recv(fd, buf, sizeof(buf), 0); if (n <= 0) { ::close(fd); fd = -1; return false; }
        bl = n; bp = 0; return true;
    }
public:
    bool connect(const char *h, uint16_t port, int) {
        stop(); fd = socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port); inet_pton(AF_INET, h, &a.sin_addr);
        if (::connect(fd, (sockaddr *)&a, sizeof(a))) { ::close(fd); fd = -1; return false; } return true;
    }
    bool connected() { if (bp < bl) return true; if (fd < 0) return false; pollfd p{fd, POLLIN, 0}; if (poll(&p, 1, 0) > 0) { char c; if (::recv(fd, &c, 1, MSG_PEEK) <= 0) { ::close(fd); fd = -1; return false; } } return true; }
    int available() { return fill() ? bl - bp : 0; }
    int read() { return fill() ? buf[bp++] : -1; }
    int read(uint8_t *o, int n) { if (!fill()) return 0; int k = bl - bp < n ? bl - bp : n; memcpy(o, buf + bp, k); bp += k; return k; }
    void print(const char *s) { if (fd >= 0) ::send(fd, s, strlen(s), MSG_NOSIGNAL); }
    void printf(const char *f, ...) { char b[512]; va_list ap; va_start(ap, f); vsnprintf(b, sizeof b, f, ap); va_end(ap); print(b); }
    void stop() { if (fd >= 0) ::close(fd); fd = -1; bl = bp = 0; }
    void setNoDelay(bool) {}
};
