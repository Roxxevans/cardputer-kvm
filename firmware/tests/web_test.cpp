// Tests of the functions used by the web page:  g++ -O2 -o web_test web_test.cpp ../src/kvmproto.cpp && ./web_test
#include "../src/kvmproto.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <array>
static std::vector<std::array<uint8_t,8>> K; static std::vector<std::array<uint8_t,4>> R; static std::vector<std::array<uint8_t,6>> A;
static void ab(const uint8_t r[6]){ std::array<uint8_t,6> a; memcpy(a.data(),r,6); A.push_back(a);}
static void k(const uint8_t r[8]){ std::array<uint8_t,8> a; memcpy(a.data(),r,8); K.push_back(a);}
static void rl(const uint8_t r[4]){ std::array<uint8_t,4> a; memcpy(a.data(),r,4); R.push_back(a);}
static int ok=0, tot=0;
static void chk(const char*n,bool c){tot++; ok+=c; printf("%s %s\n", c?"OK  ":"FAIL", n);}
int main(){
  KvmHid h; h.sendKbd=k; h.sendRel=rl; h.sendAbs=ab;
  kvmKey(h, 1, true);  chk("A pressed -> 0x04", K.back()[2]==0x04);
  kvmKey(h, 77, true); chk("Left Ctrl -> mod 01", K.back()[0]==0x01 && K.back()[2]==0x04);
  kvmKey(h, 1, false); chk("A released, Ctrl stays", K.back()[0]==0x01 && K.back()[2]==0);
  kvmKey(h, 1, true); kvmKey(h, 1, true); chk("pressed twice is not duplicated", K.back()[2]==4 && K.back()[3]==0);
  kvmReleaseAll(h); chk("release all: keyboard empty", K.back()==(std::array<uint8_t,8>{}) );
  chk("release all: mouse without buttons", R.back()==(std::array<uint8_t,4>{}) );
  R.clear(); kvmRelMouse(h, 1, 10, -5, 0);
  chk("small mouse move: one report", R.size()==1 && R[0][0]==1 && (int8_t)R[0][1]==10 && (int8_t)R[0][2]==-5);
  R.clear(); kvmRelMouse(h, 0, 300, -200, 0);
  int sx=0, sy=0; bool lim=true; for(auto&r:R){sx+=(int8_t)r[1]; sy+=(int8_t)r[2]; if((int8_t)r[1]<-127||(int8_t)r[2]<-127) lim=false;}
  chk("big mouse move split, exact sum", R.size()==3 && sx==300 && sy==-200 && lim);
  R.clear(); kvmRelMouse(h, 2, 0, 0, 0); chk("right button only", R.size()==1 && R[0][0]==2);
  R.clear(); kvmRelMouse(h, 0, 0, 0, -3); chk("wheel", R.size()==1 && (int8_t)R[0][3]==-3);
  R.clear(); kvmRelMouse(h, 0xFF, 0, 0, 0); chk("button bits beyond 5 ignored", R[0][0]==0x1F);
  kvmAbsMouse(h, 1, 16384, 32767, 0); chk("absolute bottom-centre with left button", A.back()[0]==1 && (A.back()[1]|A.back()[2]<<8)==16384 && (A.back()[3]|A.back()[4]<<8)==32767);
  kvmAbsMouse(h, 0, 40000, 0, 2); chk("absolute beyond the limit clamped + wheel", (A.back()[1]|A.back()[2]<<8)==32767 && (int8_t)A.back()[5]==2);
  printf("%d/%d\n", ok, tot); return ok==tot?0:1;
}
