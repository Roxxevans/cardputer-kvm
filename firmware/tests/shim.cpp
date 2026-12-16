// Host-side wrapper around the protocol logic, driven by test.py
#include "../src/kvmproto.h"
#include <cstdio>
#include <cstring>
#include <string>
// reads lines: "F <hex16> <ms>" (bytes from the serial), "T <ms>" (timeout), "U 0|1" (usb online), "L <leds>"
static void pr(const char* n, const uint8_t* r, int len){ printf("%s ", n); for(int i=0;i<len;i++) printf("%02x", r[i]); printf("\n"); }
static void k(const uint8_t r[8]){ pr("KBD", r, 8); }
static void a(const uint8_t r[6]){ pr("ABS", r, 6); }
static void rl(const uint8_t r[4]){ pr("REL", r, 4); }
int main(){
  KvmHid h; KvmFramer f; h.sendKbd=k; h.sendAbs=a; h.sendRel=rl; h.usbOnline=true;
  char line[256]; uint8_t resp[8];
  while(fgets(line,sizeof line,stdin)){
    if(line[0]=='F'){ char hex[64]; unsigned ms; sscanf(line+2,"%63s %u",hex,&ms);
      for(size_t i=0;i<strlen(hex)/2;i++){ unsigned b; sscanf(hex+2*i,"%2x",&b); if(kvmFeed(h,f,(uint8_t)b,ms,resp)) pr("RESP",resp,8);} }
    else if(line[0]=='T'){ unsigned ms; sscanf(line+2,"%u",&ms); if(kvmTimeout(h,f,ms,resp)) pr("RESP",resp,8); }
    else if(line[0]=='U'){ h.usbOnline = line[2]=='1'; }
    else if(line[0]=='L'){ unsigned l; sscanf(line+2,"%u",&l); h.leds=l; }
    fflush(stdout);
  }
}
