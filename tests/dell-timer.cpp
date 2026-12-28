// SPDX-License-Identifier: MIT
// Exercise the actual patched timer callback through the beginning of the
// non-PLL path. No IOKit, MMIO or userland calls are made by this test.
#include <cassert>
#include <cstdint>
#include <cstdio>
static uint64_t tick,announced;
static unsigned divReq,asked,notifications,lateTicks;
static uint64_t mach_absolute_time(){return tick;}
static uint64_t mach_continuous_time(){return tick+7;}
static unsigned dell_setup_divisor(){++asked;return divReq;}
static void native_legacy_vsync_observed(unsigned event,unsigned hz){
    assert(hz==60 || hz==120);
    if(event==3)++lateTicks;
}
static void native_legacy_vsync_notify(void *who,uint64_t now,uint64_t continuous,uint64_t period){
    assert(who && now==tick && continuous==tick+7);
    ++notifications;announced=period;
}
struct Timer {
    unsigned arms=0;
    uint64_t due=0;
    void wakeAtTime(uint64_t t){assert(t>tick);++arms;due=t;}
};
struct Display {
    bool primary=true,bootMapping=true,directOn=false,gopVsyncPll=false,gopTimedPresent=false;
    bool vsyncArmed=true,wanted=true;
    unsigned vsyncHz=60;
    uint64_t vsyncNext=100,vsyncInterval=100;
    Timer *vsyncTimer=nullptr;
    bool vsyncWanted(){return wanted;}
#include "timer.inc"
};
int main(){
    Timer t;
    Display d;
    d.vsyncTick();
    assert(!asked && !notifications && !d.vsyncArmed);
    d.vsyncTimer=&t;d.wanted=false;d.vsyncTick();
    assert(!asked && !notifications && !t.arms);
    d.wanted=true;
    const unsigned values[]={2,3,4,6,12,2};
    for(auto v:values) {
        divReq=v;tick=d.vsyncNext;d.vsyncTick();
        assert(announced==v*100 && t.due==tick+announced && d.vsyncArmed);
        assert(d.vsyncInterval==100 && !lateTicks);
    }
    assert(asked==6 && t.arms==6 && notifications==6);
    tick=t.due+8000;d.vsyncTick();
    assert(lateTicks==1 && t.due==tick+200 && asked==7);
    for(unsigned i=0;i<6;++i){
        Display other;
        other.vsyncTimer=&t;
        if(i==0)other.directOn=true;
        if(i==1)other.primary=false;
        if(i==2)other.bootMapping=false;
        if(i==3)other.vsyncHz=120;
        if(i==4)other.gopVsyncPll=true;
        if(i==5)other.gopTimedPresent=true;
        tick=100;other.vsyncTick();assert(asked==7 && announced==100 && t.due==200);
    }
    puts("PASS GOP software timer period, thermal transitions, no catch-up, unsupported mode isolation");
}
