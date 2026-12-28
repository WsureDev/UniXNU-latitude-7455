// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only dependencies for the pinned display's real gate, GPU completion,
// timer tick and macOS cancellation code. No rendering or physical mappings.
#include "DellFrame.h"
#include <cstdint>
#include <cstdio>
#include <cassert>
#define NATIVE_LEGACY_MACOS 1
struct OriginalLegacySwapRequest {};
struct DirectSlot {uint64_t physical,midPhysical,lastPhysical;};
struct NativeAdrenoSurfaceFenceInfo {
    uint32_t global_submitted,global_retired,ring_done[2],detail_state,surf_target[2],recovery_epoch,flags;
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
static uint32_t native_legacy_direct[14],submitted,finished,result,errors,ok,waits;
static bool poll(uint32_t *s,uint32_t *f,uint32_t *detail) {
    detail[2]=result;
    if(result!=2)return false;
    *s=submitted;*f=finished;return true;
}
extern "C" void dell_frame_sync(bool success){if(success)++ok;else ++waits;}
static uint64_t mach_absolute_time(){return now;}
static void absolutetime_to_nanoseconds(uint64_t t,uint64_t *n){*n=t;}
static uint64_t nowUs(){return now/1000;}
static void gpuTraceEvent(unsigned,...){}
enum {GpuTraceDisplayFence=22,kIOReturnNotReady=1};
static void native_legacy_transfer_observed(unsigned rc,const void *,uint64_t bytes){assert(rc&&!bytes);++errors;}
struct Timer {
    unsigned delay=0;
    void setTimeoutUS(unsigned n){delay=n;}
    void cancelTimeout(){delay=0;}
};
struct Dummy {void reset(){} void cancelPendingWork(){} bool hasDeferredRetire(){return false;}};
struct Phase1Write {~Phase1Write(){assert(false);}};
struct Frame {
    unsigned width=2560,height=1596,reads=0;
    uint32_t lastFenceWaitUs=0;
    uint64_t vsyncPllAnchor=0,measuredPeriod=0,lastConfirmedLatchAbs=0,pendingSwapTime=0;
    uint64_t validatedAt[8]={},validatedAtMach[8]={},traceRequestIds[8]={};
    int pendingSlot=-1,stagedSlot=-1;
    uint32_t stagedStride=0;
    unsigned takenSwaps[8]={};
    Timer timer,*fenceTimer=&timer,*latchTimer=nullptr;
    const OriginalLegacySwapRequest *head=nullptr,*latchRequest=nullptr,*gpuRequest=nullptr,*validated[8]={};
    bool fenceWakeSource=false,traceGpuComplete=false,directOn=false,gpuBypass=false,phase1=false;
    bool shadowValid=true,latchCoarseWake=false,gpuRetired=false,transferred=false;
    Dummy periodEst,scanReturn,snapshotPin;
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
int main(){
    Frame d;
    OriginalLegacySwapRequest a,b;
    d.head=&a;
    d.kickSwapQueue();assert(errors==1 && !d.reads); // no provider
    queryDetail=poll;d.fenceTimer=nullptr;
    d.kickSwapQueue();assert(errors==2 && !d.reads);
    d.fenceTimer=&d.timer;d.kickSwapQueue();
    assert(!d.reads && !d.fenceCaptured && d.timer.delay==200);
    result=1;d.fenceTick();assert(!d.reads && !d.fenceCaptured); // busy
    result=2;submitted=73;finished=71;d.fenceTick();
    assert(!d.reads && d.fenceCaptured && d.fenceTarget==73);
    result=3;now+=251000000;d.fenceTick();
    assert(!d.reads && d.fenceSlow && d.fenceTarget==73);
    result=2;submitted=77;finished=72;d.fenceTick();assert(!d.reads && d.fenceTarget==73);
    finished=73;d.fenceTick();assert(d.reads==1 && !d.fenceFor && !d.timer.delay);
    d.fenceTick();assert(d.reads==1); // stale timer
    d.head=&b;d.kickSwapQueue();assert(d.fenceFor==&b && d.fenceTarget==77);
    d.validated[0]=&b;
    assert(!d.cancelSwapsAfterTimeout() && !d.timer.delay && !d.shadowValid && !d.fenceCaptured && !d.validated[0]);
    assert(!d.fenceFor);d.fenceTick();assert(d.reads==1);
    submitted=UINT32_MAX;finished=UINT32_MAX-1;d.kickSwapQueue();assert(d.fenceTarget==UINT32_MAX);
    submitted=1;finished=0;d.fenceTick();assert(d.reads==2); // wrap
    d.head=&a;submitted=2;finished=1;d.kickSwapQueue();
    d.head=&b;submitted=3;finished=2;d.fenceTick();assert(d.reads==2 && d.fenceTarget==3);
    finished=3;d.fenceTick();assert(d.reads==3 && waits==9 && ok==3);
    std::puts("PASS actual Dell CPU gate, busy/missing/slow GPU, frozen target, wrap, timer retry, cancellation and head reuse");
}
