// SPDX-License-Identifier: BSD-2-Clause-Patent
// Board lifecycle for UniXNU GopFramebuffer on macOS 26C5035r.
// Based on UniXNU-sheng LegacyDisplayProbe.cpp, without the SM8550 DPU.
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
#include <machine/machine_routines.h>
#include <sys/proc.h>

namespace {
IOService *pending;
bool initialized;
PE_Video panel;
unsigned offered, retired, copied, rejected, faults, clients, stage, lastHz;
unsigned opens, validated, invalidSurfaces, powerEvents, vsyncs, missed;
unsigned lastPower = UINT32_MAX;
unsigned bgraMaps, xrMaps, halfMaps, blanks, deferred, synchronizedFrames;
unsigned fullWrites, partialWrites, unchanged, maxTicks;
uint64_t writtenBytes;
bool valid(const PE_Video &v) {
    return v.v_baseAddr && v.v_width && v.v_height && v.v_depth == 32 &&
           !v.v_rotate && v.v_width <= 16384 && v.v_height <= 16384 &&
           v.v_rowBytes >= 4 * v.v_width && v.v_rowBytes <= 131072 &&
           v.v_baseAddr <= UINT64_MAX - uint64_t(v.v_rowBytes) * v.v_height;
}
unsigned count(unsigned &counter) { return __atomic_add_fetch(&counter, 1u, __ATOMIC_RELAXED); }
unsigned sample(const unsigned &counter) { return __atomic_load_n(&counter, __ATOMIC_RELAXED); }
}

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
extern kern_return_t OSKextLoadKextWithIdentifier(const char *);
extern volatile int native_iogpu_load_status;
extern void yoga_software_aes_probe(void);
extern void yoga_ethernet_probe(void);
extern void dell_hid_start(void);
extern void dell_gop_copy(void);
extern void dell_bootlog_row(const char *,unsigned);
void dell_frame_source(bool,bool);
void dell_frame_sync(bool,unsigned);
void dell_frame_poll(unsigned,uint64_t,unsigned);
void dell_frame_work(uint64_t,uint64_t);
void dell_present_slot(unsigned,uint64_t,bool);
void dell_refresh_request(void);
void dell_frame_view(unsigned,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t);
void dell_display_status(void);
void native_legacy_display_static_init(void) __asm__("__GLOBAL__sub_I_NativeLegacyDisplay.cpp");
IOService *native_legacy_display_allocate(void);

void native_legacy_display_probe(void) {
    if (initialized) return;
    initialized = true;
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) { IOLog("Yoga FB: no loader context\n"); return; }
    native_legacy_display_static_init();
    auto rc = OSMetaClass::postModLoad(handle);
    if (rc || PE_current_console(&panel) || !valid(panel)) {
        IOLog("Yoga FB: registration=%x or unsupported GOP\n", (unsigned)rc);
        return;
    }
    IOService *display = native_legacy_display_allocate();
    if (!display || !display->metaCast("IOMobileFramebufferLegacy") ||
        !display->metaCast("IOMobileFramebuffer") || !display->init()) {
        if (display) display->release();
        IOLog("Yoga FB: display init failed\n");
        return;
    }
    pending = display;
    IOLog("Yoga FB: pending %ux%u stride=%u\n", (unsigned)panel.v_width,
          (unsigned)panel.v_height, (unsigned)panel.v_rowBytes);
}

void native_legacy_display_late_probe(void) {
    IOService *display = pending;
    if (!display) { IOLog("Yoga FB: no pending display at IOBSD\n"); return; }
    pending = nullptr;
    auto rc = OSKextLoadKextWithIdentifier("com.apple.iokit.IOSurface");
    auto *match = IOService::serviceMatching("IOSurfaceRoot");
    auto *root = match ? IOService::waitForMatchingService(match, 5000000000ULL) : nullptr;
    if (match) match->release();
    PE_Video v = {};
    if (rc || !root || PE_current_console(&v) || !valid(v) ||
        panel.v_baseAddr != v.v_baseAddr || panel.v_rowBytes != v.v_rowBytes ||
        panel.v_width != v.v_width || panel.v_height != v.v_height) {
        IOLog("Yoga FB: check IOSurface=%x root=%u and GOP handoff\n", (unsigned)rc, unsigned(root != nullptr));
        if (root) root->release();
        display->release();
        return;
    }
    root->release();
    // Report stock IOGPUFamily load status (AppleDisplayManager is not in the
    // 26C5035r prelinked closure; never manufacture a synthetic manager).
    IOLog("Yoga panel: IOGPUFamily load=%x\n", (unsigned)native_iogpu_load_status);
    auto *parent = IOService::getResourceService();
    auto *tree = IORegistryEntry::fromPath("/arm-io", gIODTPlane);
    auto *nub = new IOService;
    auto *mem = IODeviceMemory::withRange(v.v_baseAddr, uint64_t(v.v_rowBytes) * v.v_height);
    auto *array = OSArray::withCapacity(1);
    const char type[] = "display-subsystem";
    auto *data = OSData::withBytes(type, sizeof(type));
    bool attached = false, running = false, dt = false, matched = false, linked = false;
    if (parent && tree && nub && mem && array && data && nub->init() &&
        array->setObject(mem) && nub->setProperty("device_type", data)) {
        nub->setDeviceMemory(array);
        nub->setName("NativeGOPFramebuffer");
        if (v.v_width == 2944 && v.v_height == 1840) {
            uint32_t dpi = 239;
            nub->setProperty("dot-pitch", &dpi, sizeof(dpi));
        } else if (v.v_width == 2560 && (v.v_height == 1596 || v.v_height == 1600)) {
            // Dell AUO0BA4 EDID: 2560 x 1600 in 301 x 188 mm. Use the
            // firmware's visible height and mapping, including 1596 rows.
            uint32_t dpi = 216;
            const bool ok = nub->setProperty("dot-pitch", &dpi, sizeof(dpi));
            IOLog("Dell panel: %ux%u stride=%u dpi=%u set=%u\n", unsigned(v.v_width),
                  unsigned(v.v_height), unsigned(v.v_rowBytes), dpi, unsigned(ok));
        }
        attached = nub->attach(parent);
        running = attached && nub->start(parent);
        if (running) {
            nub->setName("gop-display", gIODTPlane);
            dt = nub->attachToParent(tree, gIODTPlane);
            SInt32 score = 0;
            matched = dt && display->probe(nub, &score) == display;
            linked = matched && display->attach(nub);
        }
    }
    bool started = linked && display->start(nub);
    if (started) {
        // Publish the fully attached DT provider for catalogue matching.
        nub->registerService();
    }
    IOLog("Yoga FB: IOSurface ready nub=%u dt=%u match=%u start=%u\n",
          unsigned(running), unsigned(dt), unsigned(matched), unsigned(started));
    if (!started) {
        if (linked) display->detach(nub);
        if (dt) nub->detachFromParent(tree, gIODTPlane);
        if (running) nub->stop(parent);
        if (attached) nub->detach(parent);
        display->release();
        if (nub) nub->release();
    }
    if (tree) tree->release();
    if (mem) mem->release();
    if (array) array->release();
    if (data) data->release();
    // Unblock AppleImage4 (/defaults expert lock) and IOTimeSyncFamily/clocksyncd (WindowServer).
    yoga_software_aes_probe();
    dell_hid_start();
    yoga_ethernet_probe();
}

bool native_legacy_gop_mapping_observed(IOService *, IOMemoryMap *map, uint32_t w, uint32_t h) {
    return map && w == panel.v_width && h == panel.v_height &&
        map->getPhysicalAddress() == panel.v_baseAddr && map->getVirtualAddress() &&
        map->getLength() == uint64_t(panel.v_rowBytes) * h;
}
bool native_legacy_prepare_scanout(void) {
    return !ml_at_interrupt_context() && ml_get_interrupts_enabled();
}
bool native_legacy_gpu_offer(void *, IOMemoryDescriptor *mem, uint64_t stride,
                             uint32_t w, uint32_t h, uint32_t fmt) {
    if (count(offered) == 1)
        IOLog("Yoga GPU: IOSurface %ux%u fmt=%x stride=%llu bytes=%llu no owned ring, CPU fallback\n",
              w, h, fmt, stride, mem ? (uint64_t)mem->getLength() : 0ULL);
    // Never acknowledge a GPU handoff without a mapped surface and a completion path.
    return false;
}
void native_legacy_transfer_observed(IOReturn rc, const void *, uint64_t bytes) {
    if (rc || !bytes) {
        if (count(faults) <= 3) IOLog("Yoga FB: transfer=%x bytes=%llu\n", (unsigned)rc, bytes);
    } else if (count(copied) == 1) {
        dell_gop_copy();
        IOLog("Yoga FB: first GOP copy bytes=%llu\n", bytes);
    }
}
void native_legacy_registration_observed(IOService *) { IOLog("Yoga FB: registered\n"); }
void native_legacy_swap_stage(unsigned s) { __atomic_store_n(&stage, s, __ATOMIC_RELAXED); }
void native_legacy_client_enter(task_t, uint32_t type) {
    if (count(opens) <= 12)
        IOLog("Yoga FB: request pid=%d type=%u\n", (int)proc_selfpid(), (unsigned)type);
}
void native_legacy_client_observed(IOReturn rc, IOUserClient *) {
    if (!rc) count(clients);
    if (sample(opens) <= 12) IOLog("Yoga FB: open=%x pid=%d\n", (unsigned)rc, (int)proc_selfpid());
}
void native_legacy_pm_observed(unsigned event, IOReturn rc, unsigned long ordinal) {
    if (event == 4 && !rc) __atomic_store_n(&lastPower, (unsigned)ordinal, __ATOMIC_RELAXED);
    if (count(powerEvents) <= 8)
        IOLog("Yoga FB: pm event=%u ordinal=%lu result=%x\n", event, ordinal, (unsigned)rc);
}
void native_legacy_frame_observed(unsigned kind,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t) {
    if (kind==1) count(blanks);
}
void native_legacy_frame_colors_observed(const uint32_t *,const uint64_t *,uint64_t) {}
void native_legacy_swap_validation_observed(bool ok,unsigned why,const void *,const void *) {
    if (ok) count(validated);
    if (!ok && count(rejected) <= 3) IOLog("Yoga FB: rejected swap reason=%u\n", why);
}
void native_legacy_surface_rejected(uint64_t w, uint64_t h, uint32_t fmt, uint32_t planes,
                                    uint64_t stride, uint64_t allocation, uint64_t bytes) {
    if (count(invalidSurfaces) <= 3)
        IOLog("Yoga FB: rejected surface %llux%llu fmt=%x planes=%u stride=%llu allocation=%llu bytes=%llu\n",
              w, h, fmt, planes, stride, allocation, bytes);
}
void dell_frame_source(bool xr10,bool half) { count(xr10 ? xrMaps : (half ? halfMaps : bgraMaps)); }
// Count only intervals between consecutive probes of the same queue head.
// They include the work-loop delay. No GPU, input or thermal registers are
// read here and the boot log worker never waits for the renderer.
static unsigned busyPolls,pendingPolls,otherPolls,maxDepth,maxWaitUs;
static uint64_t lockUs,gpuUs,otherUs,waitedUs,mappedUs,copiedUs;
static void addTime(uint64_t &total,uint64_t delta) {
    __atomic_fetch_add(&total,delta,__ATOMIC_RELAXED);
}
static unsigned long long readTime(const uint64_t &total) {
    return (unsigned long long)__atomic_load_n(&total,__ATOMIC_RELAXED);
}
static unsigned permits,heldPermits,failedTimers,periodUs,highHoldUs,refreshEdits;
static uint64_t heldTotal;
void dell_refresh_request() {count(refreshEdits);}
void dell_present_slot(unsigned interval,uint64_t waited,bool failed) {
    count(permits);
    __atomic_store_n(&periodUs,interval,__ATOMIC_RELAXED);
    if(failed)count(failedTimers);
    if(waited) {
        addTime(heldTotal,waited);
        if(waited>sample(highHoldUs))
            __atomic_store_n(&highHoldUs,unsigned(waited>UINT32_MAX?UINT32_MAX:waited),__ATOMIC_RELAXED);
        count(heldPermits);
    }
}
static void presentStatus() {
    char text[224];
    const unsigned held=sample(heldPermits),errors=sample(failedTimers);
    const int n=snprintf(text,sizeof text,
        "\nThena submit permits=%u held=%u errors=%u attrs=%u period_us=%u total_us=%llu peak_us=%u\n",
        sample(permits),held,errors,sample(refreshEdits),sample(periodUs),readTime(heldTotal),sample(highHoldUs));
    if(n>0 && n<int(sizeof text))dell_bootlog_row(text,unsigned(n));
}
void dell_frame_poll(unsigned reason,uint64_t us,unsigned depth) {
    if(reason==1) {count(busyPolls);addTime(lockUs,us);}
    else if(reason==2) {
        count(pendingPolls);addTime(gpuUs,us);
        if(depth>sample(maxDepth))__atomic_store_n(&maxDepth,depth,__ATOMIC_RELAXED);
    } else {count(otherPolls);addTime(otherUs,us);}
}
void dell_frame_sync(bool complete,unsigned waited) {
    count(complete ? synchronizedFrames : deferred);
    if(!complete)return;
    addTime(waitedUs,waited);
    if(waited>sample(maxWaitUs))__atomic_store_n(&maxWaitUs,waited,__ATOMIC_RELAXED);
}
void dell_frame_work(uint64_t mapUs,uint64_t copyUs) {
    addTime(mappedUs,mapUs);addTime(copiedUs,copyUs);
}
// Index order follows DellViewEvent. Source addresses and identifiers
// never enter the log, only aggregate durations and counts.
static unsigned viewEvents[4],largePaints,maxPaintUs;
static uint64_t openTime,flushTime,closeTime,largeTime;
void dell_frame_view(unsigned event,uint64_t openUs,uint64_t flushUs,
                     uint64_t closeUs,uint64_t writes,uint64_t copyUs) {
    count(viewEvents[event<4?event:0]);
    addTime(openTime,openUs);addTime(flushTime,flushUs);addTime(closeTime,closeUs);
    if(writes>=(1ull<<20)) {count(largePaints);addTime(largeTime,copyUs);}
    if(copyUs>sample(maxPaintUs))__atomic_store_n(&maxPaintUs,unsigned(copyUs>UINT32_MAX?UINT32_MAX:copyUs),__ATOMIC_RELAXED);
}
static void viewStatus() {
    if(!sample(synchronizedFrames))return;
    char text[336];
    const int n=snprintf(text,sizeof text,
        "\nThena views bypass=%u shared=%u added=%u evict=%u open_us=%llu flush_us=%llu close_us=%llu large=%u large_us=%llu peak_us=%u\n",
        sample(viewEvents[0]),sample(viewEvents[1]),sample(viewEvents[2]),sample(viewEvents[3]),
        readTime(openTime),readTime(flushTime),readTime(closeTime),sample(largePaints),
        readTime(largeTime),sample(maxPaintUs));
    if(n>0 && n<int(sizeof text))dell_bootlog_row(text,unsigned(n));
}
static void renderStatus() {
    if(!sample(synchronizedFrames) && !sample(deferred))return;
    char text[352];
    const int n=snprintf(text,sizeof text,
        "\nThena render busy=%u pending=%u other=%u depth=%u lock_us=%llu gpu_us=%llu other_us=%llu wait_us=%llu max_us=%u map_us=%llu copy_us=%llu retired=%u\n",
        sample(busyPolls),sample(pendingPolls),sample(otherPolls),sample(maxDepth),
        readTime(lockUs),readTime(gpuUs),readTime(otherUs),readTime(waitedUs),sample(maxWaitUs),
        readTime(mappedUs),readTime(copiedUs),sample(retired));
    if(n>0 && n<int(sizeof text))dell_bootlog_row(text,unsigned(n));
}
void native_legacy_copy_timing_observed(uint64_t ticks,uint64_t bytes) {
    const uint64_t visible=uint64_t(panel.v_width)*panel.v_height*4;
    if(!bytes) count(unchanged);
    else if(bytes==visible) count(fullWrites);
    else count(partialWrites);
    __atomic_fetch_add(&writtenBytes,bytes,__ATOMIC_RELAXED);
    if (ticks>sample(maxTicks)) __atomic_store_n(&maxTicks,unsigned(ticks>UINT32_MAX?UINT32_MAX:ticks),__ATOMIC_RELAXED);
}
// Console handoff can suppress IOLog at the first validated swap. Emit one
// numeric row per normal log tick. A blank transfer is not a UI surface.
void dell_display_status(void) {
    presentStatus();
    viewStatus();
    renderStatus();
    char text[320];
    const int n=snprintf(text,sizeof text,
        "\nThena video full=%u partial=%u same=%u blank=%u bgra=%u xr10=%u half=%u ready=%u waits=%u bytes=%llu max_ticks=%u faults=%u\n",
        sample(fullWrites),sample(partialWrites),sample(unchanged),sample(blanks),
        sample(bgraMaps),sample(xrMaps),sample(halfMaps),sample(synchronizedFrames),sample(deferred),
        (unsigned long long)__atomic_load_n(&writtenBytes,__ATOMIC_RELAXED),sample(maxTicks),sample(faults));
    if (n>0 && n<int(sizeof text)) dell_bootlog_row(text,unsigned(n));
}
void native_legacy_retirement_observed(IOService *) { count(retired); }
void native_legacy_gpu_fallback_observed(int) { count(faults); }
void native_legacy_vsync_observed(unsigned event,unsigned hz) {
    if (event == 1) count(vsyncs);
    if (event == 3) count(missed);
    __atomic_store_n(&lastHz,hz,__ATOMIC_RELAXED);
}
__attribute__((noreturn)) void native_legacy_backend_guard(unsigned slot,void *,void *) {
    panic("Yoga FB: unsupported Legacy slot %u", slot);
}
// Live Adreno740 (libAdreno740.a) provides native_adreno_fences*, display watch,
// and native_gpu_trace_* hooks. GPU direct-scanout handoff stays disabled until
// NativeGOPPresenter + AdrenoMetal userland bundle arrive in the next round.
IOReturn native_gop_handoff_call(uint32_t, task_t, const void *, size_t, void *, size_t) {
    return kIOReturnUnsupported;
}
IOMemoryDescriptor *native_gop_handoff_memory(void) { return nullptr; }
void yoga_display_report(void) {
    IOLog("Yoga FB: clients=%u offers=%u copies=%u retired=%u rejected=%u errors=%u stage=%u hz=%u\n",
          sample(clients),sample(offered),sample(copied),sample(retired),sample(rejected),sample(faults),sample(stage),sample(lastHz));
    IOLog("Yoga FB: requests=%u power=%u vsync=%u late=%u validated=%u invalidSurfaces=%u\n",
          sample(opens),sample(lastPower),sample(vsyncs),sample(missed),sample(validated),sample(invalidSurfaces));
}
}
