// Cardputer-KVM - three separate USB HID interfaces (boot keyboard, absolute mouse, boot relative mouse)
#pragma once
#include <stdint.h>
enum { HID_KBD = 0, HID_ABS = 1, HID_REL = 2 };
bool hidUsbBegin();                                  // before USB.begin()
void hidUsbSend(int which, const uint8_t *report);   // queued, non-blocking
void hidUsbPoll();                                   // in the loop: retries pending transfers
uint8_t hidUsbLeds();                                // keyboard LEDs set by the PC
bool hidUsbMounted();
bool hidUsbSuspended();
