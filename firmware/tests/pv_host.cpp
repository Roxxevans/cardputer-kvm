#include "pv_shim.h"
#include "pvcode.inc"
#include <stdlib.h>
// Runs the real preview task against a cardkvm-video on 127.0.0.1; prints what it receives.
int main(int argc, char **argv) {
    pvMux = new std::mutex;   // pvBuf is a static array in the firmware
    strcpy(pvHost, "127.0.0.1"); strcpy(pvTok, argv[1]); pvPort = atoi(argv[2]);
    int seconds = atoi(argv[3]);
    std::thread t(pvTask, nullptr); t.detach();
    pvRun = true;
    uint32_t t0 = millis(); int frames = 0; char name[64];
    while (millis() - t0 < (uint32_t)seconds * 1000) {
        if (millis() - t0 > 1500 && pvZ == 1) { pvMux->lock(); pvZ = 2; pvX = 0.25f; pvY = 0.25f; pvMux->unlock(); printf("zoom x2\n"); }
        if (millis() - t0 > 3000 && !lastAbsMs) { lastAbsX = 16384; lastAbsY = 8192; lastAbsMs = millis() | 1; printf("mouse dal Cardputer 0.5 0.25\n"); }
        if (pvLen > 0) {
            snprintf(name, sizeof name, "/tmp/pv_f%03d.jpg", frames);
            FILE *f = fopen(name, "wb"); fwrite(pvBuf, 1, pvLen, f); fclose(f);
            printf("frame %d len %d cx %d cy %d err %d t %u\n", frames, pvLen, pvCx, pvCy, pvErr, millis() - t0);
            frames++;
            pvMux->lock(); pvLen = 0; pvMux->unlock();
        }
        if (lastAbsMs) lastAbsMs = millis() | 1;
        vTaskDelay(5);
    }
    printf("fotogrammi %d err %d\n", frames, pvErr);
    return 0;
}
