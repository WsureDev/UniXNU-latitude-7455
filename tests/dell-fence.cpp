// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only dependencies for the pinned display's real gate, GPU completion,
// timer tick and macOS cancellation code. No rendering or physical mappings.
#include "DellFrame.h"
#include <cstdint>
#include <cstdio>
#include <cassert>
#include <string>
#define NATIVE_LEGACY_MACOS 1
struct OriginalLegacySwapRequest {};
struct DirectSlot {uint64_t physical,midPhysical,lastPhysical;};
struct NativeAdrenoSurfaceFenceInfo {
    uint32_t global_submitted,global_retired,ring_done[2],surf_target[2],recovery_epoch,detail_state,flags;
};
static bool (*queryDetail)(uint32_t*,uint32_t*,uint32_t*);
static bool (*queryLegacy)(uint32_t*,uint32_t*);
static bool (*surface)(uint64_t,uint64_t,uint64_t,NativeAdrenoSurfaceFenceInfo*);
static void (*arm)(uint32_t,uint32_t,uint32_t,bool);
static void (*disarm)();
#define native_adreno_fences_detail (*queryDetail)
#define native_adreno_fences (*queryLegacy)
#define native_adreno_surface_fence (*surface)
#define native_adreno_arm_display_watch (*arm)
#define native_adreno_disarm_display_watch (*disarm)
static uint64_t now=12345,native_legacy_swap_timeouts,native_legacy_last_display_wait,native_legacy_e1_stats[16];
static uint32_t native_legacy_direct[14],submitted,finished,result,errors;
static unsigned synchronizedFrames,deferred,retired,slotRequest;
extern "C" unsigned dell_submit_us(){return slotRequest;}
static std::string line;
static void dell_bootlog_row(const char *s,unsigned length) {line.assign(s,length);}
static unsigned count(unsigned &v){return ++v;}
static unsigned sample(const unsigned &v){return v;}
#include "meter.inc"
static bool poll(uint32_t *s,uint32_t *f,uint32_t *detail) {
    detail[2]=result;
    if(result!=2)return false;
    *s=submitted;*f=finished;return true;
}
static uint64_t mach_absolute_time(){return now;}
static void absolutetime_to_nanoseconds(uint64_t t,uint64_t *n){*n=t;}
static uint64_t nowUs(){return now/1000;}
static void gpuTraceEvent(unsigned,...){}
enum {GpuTraceDisplayFence=22,kIOReturnNotReady=1};
static void native_legacy_transfer_observed(unsigned rc,const void *,uint64_t bytes){assert(rc&&!bytes);++errors;}
struct Timer {
    unsigned delay=0;
    bool failure=false;
    int setTimeoutUS(unsigned n){if(failure)return 1;delay=n;return 0;}
    void cancelTimeout(){delay=0;}
};
struct Dummy {void reset(){} void cancelPendingWork(){} bool hasDeferredRetire(){return false;}};
struct Phase1Write {~Phase1Write(){assert(false);}};
struct Frame {
    unsigned width=2560,height=1596,reads=0,dellPowerEpoch=1;
    uint32_t lastFenceWaitUs=0;
    uint64_t vsyncPllAnchor=0,measuredPeriod=0,lastConfirmedLatchAbs=0,pendingSwapTime=0;
    uint64_t validatedAt[8]={},validatedAtMach[8]={},traceRequestIds[8]={};
    int pendingSlot=-1,stagedSlot=-1;
    uint32_t stagedStride=0;
    unsigned takenSwaps[8]={};
    Timer timer,*fenceTimer=&timer,*latchTimer=nullptr;
    const OriginalLegacySwapRequest *head=nullptr,*latchRequest=nullptr,*gpuRequest=nullptr,*validated[8]={};
    bool fenceWakeSource=false,traceGpuComplete=false,directOn=false,gpuBypass=false,phase1=false;
    bool gopVsyncPll=false,shadowValid=true,latchCoarseWake=false,gpuRetired=false,transferred=false;
    Dummy periodEst,scanReturn,snapshotPin;
    struct Views {unsigned resets=0;void clear(){++resets;}} dellViews;
    unsigned traceId(const void *){return 1;}
    void obsInc(unsigned){}
    void stat(unsigned){}
    void note(unsigned,int,const void *){}
    void advanceStagedFence(){assert(false);}
    void kickSwapQueue(){
        if(!head)return;
        const auto *request=head;
#include "gate.inc"
        ++reads;
    }
#include "fences.inc"
};

// Exercise the exact timer/gate with an always-ready animation, no VSync client.
static void cadenceChecks() {
    Frame d;
    OriginalLegacySwapRequest a,b;
    d.head=&a;submitted=finished=50;result=2;
    queryDetail=poll;
    slotRequest=33334;
    now=1000000000;
    d.kickSwapQueue();
    assert(d.reads==1 && !d.fenceFor && permits==1 && !heldPermits);
    now+=1000000;
    d.head=&b;
    d.kickSwapQueue();
    assert(d.timer.delay==32334 && d.fenceFor==&b && d.fenceTarget==50 && d.dellPacing);
    assert(d.reads==1 && !d.traceGpuComplete);
    // An early timer, then an extra client kick: no second period is added.
    now+=9000000;submitted=55;d.fenceTick();
    assert(d.timer.delay==23334 && d.fenceTarget==50 && d.reads==1);
    now+=20000000;d.kickSwapQueue();assert(d.timer.delay==3334);
    now+=3334000;
    result=1;d.fenceTick(); // query busy on due date, never consume stale readiness
    assert(d.reads==1 && !d.dellPacing && d.fenceTarget==50);
    now+=200000;result=2;d.fenceTick();
    assert(d.reads==2 && !d.fenceFor && !d.timer.delay && !d.lastFenceWaitUs);
    assert(permits==2 && heldPermits==1 && highHoldUs==32534 && heldTotal==32534);
    // No intentional delay should be mistaken for GPU wait.
    d.head=&a;now+=1000000;d.kickSwapQueue();
    assert(d.reads==2 && d.fenceTarget==55 && !d.dellPacing);
    finished=55;now+=8000000;d.fenceTick();
    assert(d.timer.delay==24334 && d.dellPacing);
    now+=24334000;d.fenceTick();
    assert(d.reads==3 && d.lastFenceWaitUs==8000 && heldPermits==2);
    // When the CPU is already behind, never hold an additional interval.
    now+=500000000;d.kickSwapQueue();assert(d.reads==4 && !d.timer.delay);
    // Rising temperature while waiting, old deadline and stale head replacement.
    now+=2000000;d.kickSwapQueue();
    assert(d.timer.delay==31334 && d.dellPacing);
    d.head=&b;now+=1000000;submitted=finished=60;slotRequest=200000;d.kickSwapQueue();
    assert(d.timer.delay==197000 && d.dellPacing && d.fenceTarget==60);
    now+=1000000;assert(!d.cancelSwapsAfterTimeout());
    assert(!d.fenceFor && !d.dellPacing && !d.timer.delay && !d.dellClock.heldUs);
    d.fenceTick();assert(d.reads==4);
    now+=1000000;d.kickSwapQueue();assert(d.reads==5);
    // Timer failure, epoch change, time regression, immediate interaction.
    now+=1000000;d.timer.failure=true;d.kickSwapQueue();
    assert(d.reads==6 && failedTimers==1 && !d.dellPacing);
    d.timer.failure=false;
    now+=1000000;d.kickSwapQueue();assert(d.dellPacing);
    ++d.dellPowerEpoch;now+=1000000;d.fenceTick();
    assert(d.reads==7 && !d.timer.delay);
    now-=100000;d.kickSwapQueue();assert(d.reads==8);
    now+=50000000;d.kickSwapQueue();assert(d.dellPacing);
    slotRequest=33334;now+=200000;d.kickSwapQueue();assert(d.reads==9);
    assert(permits==9 && failedTimers==1 && heldPermits==3);
    dell_refresh_request();
    presentStatus();assert(line.find("Thena submit permits=9 held=3 errors=1 attrs=1 period_us=33334 ")!=std::string::npos);
    const auto before=permits;
    d.directOn=true;assert(d.gpuWrote(&b));d.directOn=false;
    d.gopVsyncPll=true;assert(d.gpuWrote(&a));d.gopVsyncPll=false;
    d.gopTimedPresent=true;assert(d.gpuWrote(&b));d.gopTimedPresent=false;
    assert(permits==before);
    std::puts("PASS actual completed heads, retry, cancellation, target freeze, late/busy timer, PM, error and independent admission counts");
}
static void rates() {
    // Also ask for four presentations per second, beyond the slowest
    // current thermal band, to detect clipping inside the queue.
    for(unsigned interval : {33334u,50000u,66667u,83334u,100000u,125000u,200000u,1000000u/4}) {
        Frame d;OriginalLegacySwapRequest a;d.head=&a;
        slotRequest=interval;now=1000000000;
        unsigned rejected=0;
        // One second of independent kicks at 1 kHz. Every scheduled
        // wake is also delivered, even if no later offer arrives.
        uint64_t timer=0,arrival=now;
        while(now<2000000000) {
            if(timer && timer<=arrival) {
                now=timer;d.fenceTick();
            } else {
                now=arrival;arrival+=1000000;d.kickSwapQueue();
            }
            timer=d.timer.delay?now+d.timer.delay*1000ull:0;
            if(d.dellPacing)++rejected;
            if(timer>=2000000000 && arrival>=2000000000)break;
        }
        const unsigned bound=(1000000+interval-1)/interval;
        assert(d.reads==bound && rejected>=900);
        std::printf("PASS no VSync client, period=%u us, admissions=%u in one second\n",interval,d.reads);
    }
}
static void refreshRanges(){
    const uint64_t base=(1ull<<32)/60,cap=(1ull<<32)/30;
    uint64_t fixed[6]={base,320000,base,320000,12,34};
    assert(dellRefreshRange(fixed,false,640000));
    assert(fixed[0]==cap && fixed[1]==640000 && fixed[2]==cap && fixed[3]==640000 && fixed[4]==12 && fixed[5]==34);
    assert(!dellRefreshRange(fixed,false,640000));
    uint64_t flex[6]={base+1,320000,(1ull<<32)/24,800000,34,56};
    assert(dellRefreshRange(flex,false,640000));
    assert(flex[0]==cap && flex[1]==640000 && flex[2]==(1ull<<32)/24 && flex[3]==800000);
    uint64_t odd[4]={base,320000,base+21,380000};
    assert(!dellRefreshRange(odd,false,640000) && odd[0]==base);
    assert(!dellRefreshRange(nullptr,true,640000) && !dellRefreshRange(odd,true,0));
    assert(dellRefreshRange(odd,true,640000) && odd[3]==640000);
    std::puts("PASS compositor attributes for 60 Hz only, preserve longer maximum interval and step");
}

int main(){
    viewStatus();renderStatus();assert(line.empty());
    Frame d;
    OriginalLegacySwapRequest a,b;
    d.head=&a;
    d.kickSwapQueue();assert(errors==1 && !d.reads); // no provider
    queryDetail=poll;d.fenceTimer=nullptr;
    d.kickSwapQueue();assert(errors==2 && !d.reads);
    d.fenceTimer=&d.timer;d.kickSwapQueue();
    assert(!d.reads && !d.fenceCaptured && d.timer.delay==200);
    now+=200000;result=1;d.fenceTick();assert(!d.reads && !d.fenceCaptured); // busy
    now+=800000;result=2;submitted=73;finished=71;d.fenceTick();
    assert(!d.reads && d.fenceCaptured && d.fenceTarget==73);
    assert(d.timer.delay==500);
    now+=4000000;d.fenceTick();assert(d.timer.delay==1250);
    result=3;now+=246000000;d.fenceTick();
    assert(!d.reads && d.fenceSlow && d.fenceTarget==73);
    assert(d.timer.delay==2000);
    now+=2000000;result=2;submitted=77;finished=72;d.fenceTick();assert(!d.reads && d.fenceTarget==73);
    now+=2000000;finished=73;d.fenceTick();assert(d.reads==1 && !d.fenceFor && !d.timer.delay);
    dell_frame_work(800,2250);dell_frame_work(10,50);
    renderStatus();
    assert(line=="\nThena render busy=1 pending=3 other=2 depth=2 lock_us=800 gpu_us=252000 other_us=2200 wait_us=255000 max_us=255000 map_us=810 copy_us=2300 retired=0\n");
    dell_frame_view(DellAdded,75,100,3,1u<<20,2100);
    dell_frame_view(DellShared,1,110,2,4,310);
    dell_frame_view(DellReplaced,25,90,45,(1u<<20)-4,75);
    dell_frame_view(DellUncached,25,105,50,0,55);
    viewStatus();
    assert(line=="\nThena views bypass=1 shared=1 added=1 evict=1 open_us=126 flush_us=405 close_us=100 large=1 large_us=2100 peak_us=2100\n");
    d.fenceTick();assert(d.reads==1); // stale timer
    d.head=&b;d.kickSwapQueue();assert(d.fenceFor==&b && d.fenceTarget==77);
    d.validated[0]=&b;
    assert(!d.cancelSwapsAfterTimeout() && !d.timer.delay && !d.shadowValid && !d.fenceCaptured && !d.validated[0]);
    assert(!d.fenceFor && d.dellViews.resets==1);d.fenceTick();assert(d.reads==1);
    now+=500000000;
    submitted=UINT32_MAX;finished=UINT32_MAX-1;d.kickSwapQueue();assert(d.fenceTarget==UINT32_MAX);
    submitted=1;finished=0;d.fenceTick();assert(d.reads==2); // wrap
    d.head=&a;submitted=2;finished=1;d.kickSwapQueue();
    d.head=&b;submitted=3;finished=2;d.fenceTick();assert(d.reads==2 && d.fenceTarget==3);
    finished=3;d.fenceTick();assert(d.reads==3 && deferred==10 && synchronizedFrames==3);
    assert(gpuUs==252000 && pendingPolls==5 && maxDepth==2 && maxWaitUs==255000); // no stale charges
    // Compare fixed 200 us rechecks against the real adaptive timer over
    // a deterministic 200 ms outstanding GPU job. No simulated lock lag.
    const unsigned prior=deferred;
    d.head=&a;submitted=4;finished=3;
    const uint64_t begin=now;
    d.kickSwapQueue();
    while(d.reads==3) {
        assert(d.timer.delay && d.timer.delay<=2000 && deferred-prior<1001);
        now+=d.timer.delay*1000ull;
        if(now-begin>=200000000)finished=4;
        d.fenceTick();
    }
    assert(now-begin>=200000000 && now-begin<202000000 && deferred-prior<=120);
    std::printf("PASS timer model 200ms polls=%u previous=1000 wait=%u us, reason totals and cancellation isolation\n",
        deferred-prior,d.lastFenceWaitUs);
    d.directOn=true;submitted=5;
    assert(!d.gpuWrote(&b));now+=251000000;
    assert(!d.gpuWrote(&b) && d.timer.delay==200); // unchanged direct backend
    finished=5;assert(d.gpuWrote(&b));
    cadenceChecks();rates();refreshRanges();
    std::puts("PASS actual Dell CPU gate, busy/missing/slow GPU, frozen target, wrap, timer retry, cancellation and head reuse");
}
