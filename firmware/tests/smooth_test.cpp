// Tests of the mouse smoothing:  g++ -O2 -o smooth_test smooth_test.cpp ../src/smooth.cpp ../src/kvmproto.cpp && ./smooth_test
#include "../src/smooth.h"
#include <cstdio>
#include <cstring>
#include <vector>
#include <array>
#include <cstdlib>
static std::vector<std::array<uint8_t,4>> R; static std::vector<std::array<uint8_t,6>> A;
static void rl(const uint8_t r[4]){ std::array<uint8_t,4> a; memcpy(a.data(),r,4); R.push_back(a);}
static void ab(const uint8_t r[6]){ std::array<uint8_t,6> a; memcpy(a.data(),r,6); A.push_back(a);}
static int ok=0, tot=0;
static void chk(const char*n,bool c){tot++; ok+=c; printf("%s %s\n", c?"OK  ":"FAIL", n);}
static int X(const std::array<uint8_t,6>&a){return a[1]|a[2]<<8;} static int Y(const std::array<uint8_t,6>&a){return a[3]|a[4]<<8;}
int main(){
  KvmHid h; h.sendRel=rl; h.sendAbs=ab; KvmSmooth s;
  // relative: 300 px at once -> spread out, exact sum, no big jumps
  smRel(h,s,0,300,-90,0); int n=0,sx=0,sy=0,mx=0;
  for(int t=0;t<100;t++){ size_t b=R.size(); smTick(h,s); if(R.size()>b){n++; sx+=(int8_t)R.back()[1]; sy+=(int8_t)R.back()[2]; mx=std::max(mx,abs((int8_t)R.back()[1]));} }
  chk("relative: exact sum", sx==300 && sy==-90);
  printf("     (%d report, passo massimo %d px)\n", n, mx);
  chk("relative: spread over many small steps", n>=10 && mx<=50);
  chk("relative: then it stops", (R.clear(), smTick(h,s), R.empty()));
  // click: first the pending movement, then the button
  R.clear(); smRel(h,s,0,40,0,0); smRel(h,s,1,0,0,0);
  int before=0; for(auto&r:R){ if(r[0]==1) break; before+=(int8_t)r[1]; }
  chk("click: the movement arrives before the button", before==40 && R.back()[0]==1);
  R.clear(); smRel(h,s,1,20,0,0); for(int t=0;t<50;t++) smTick(h,s);
  bool held=true; for(auto&r:R) held&=r[0]==1; chk("drag: button held during the movement", held && !R.empty());
  R.clear(); smRel(h,s,0,0,0,0); chk("release", !R.empty() && R.back()[0]==0);
  R.clear(); smRel(h,s,0,0,0,-2); smTick(h,s); chk("wheel", R.size()==1 && (int8_t)R[0][3]==-2);
  // absolute
  A.clear(); smAbs(h,s,0,1000,1000,0); chk("absolute: first point at once", A.size()==1 && X(A[0])==1000);
  A.clear(); smAbs(h,s,0,9000,5000,0); int steps=0; for(int t=0;t<40;t++){ size_t b=A.size(); smTick(h,s); if(A.size()>b) steps++; }
  bool mono=true; for(size_t i=1;i<A.size();i++) mono&=X(A[i])>=X(A[i-1]);
  chk("absolute: follows in steps, lands exactly", steps>=5 && X(A.back())==9000 && Y(A.back())==5000 && mono);
  printf("     (%d passi)\n", steps);
  A.clear(); smAbs(h,s,0,20000,20000,0); smTick(h,s); smAbs(h,s,1,20000,20000,0);
  chk("absolute: the click lands on the exact point", A.back()[0]==1 && X(A.back())==20000 && Y(A.back())==20000);
  A.clear(); smTick(h,s); chk("absolute: still = no reports", A.empty());
  printf("%d/%d\n", ok, tot); return ok==tot?0:1;
}
