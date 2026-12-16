// Cardputer-KVM - Bluetooth Low Energy (NimBLE)
//  Bluetooth keyboard + mouse to the PC (when the output is set to "Bluetooth")
#pragma once
#include <stdint.h>
#include <stddef.h>

void bleBegin(const char *name);
bool bleActive();

// output to the PC (HID over GATT)
bool bleHidConnected();
uint8_t bleLeds();
void bleSendKbd(const uint8_t r[8]);
void bleSendRel(const uint8_t r[4]);     // accumulated, sent by bleTick
void bleSendAbs(const uint8_t r[6]);     // latest position, sent by bleTick
void bleTick();                          // in the loop: sends the mouse every ~8 ms

