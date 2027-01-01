// SPDX-License-Identifier: MIT
// The early test runs after verifying
// the JMicron root and log region but before publishing the root media.
#include "DellSafety.h"
#include "DellSensors.h"
#include "DellGeni.h"
#include "DellEc.h"
#include "YogaUsbTransport.h"
#include <pexpert/pexpert.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <kern/thread.h>

extern "C" bool yoga_safe_mmio_rd32(const volatile uint32_t *,uint32_t *,uint64_t *);
extern "C" bool yoga_safe_mmio_wr32(volatile uint32_t *,uint32_t,uint64_t *);
extern "C" void yoga_bootlog_critical(void);
extern "C" void yoga_bootlog_putc(char);
extern "C" uint64_t xhci_now_us(void);
extern "C" void dell_bootlog_row(const char *,unsigned);
extern "C" void dell_hid_launch(void);
extern "C" bool dell_mt_report(Thena::Frame,const uint8_t *,unsigned,uint64_t);
extern "C" void dell_mt_status(void);
extern "C" void dell_boot_trail(unsigned,unsigned,unsigned,unsigned,unsigned,unsigned);

extern "C" kern_return_t kernel_thread_start_priority(thread_continue_t, void *, integer_t, thread_t *);
static void ecStatus();
static void ecConfigure();
static void ecLaunch();
namespace Thena {
// A separate commit selects the longer bench run. No menu flag can turn
// the preflight image into a desktop boot.
constexpr bool shortCheck = false;
// Production desktop and Setup runs have no artificial time limit.
// The thermal and sensor-loss guards in DellSafety.h stay active.
constexpr bool timedDesktop = false;
constexpr unsigned runSeconds = shortCheck ? 7 : (timedDesktop ? 180 : 0);
constexpr unsigned setupSeconds = (!shortCheck && timedDesktop) ? 900 : 0;

struct Mmio {
    struct Page { uint32_t pa; volatile uint32_t *va; IOMemoryMap *map; };
    Page pages[16];
    unsigned used;
    bool add(uint32_t pa, bool writable=false) {
        if (used>=16 || (pa&4095)) return false;
        IODeviceMemory *dev=IODeviceMemory::withRange(pa,4096);
        const unsigned options=kIOMapAnywhere|kIOMapInhibitCache|(writable ? 0u : unsigned(kIOMapReadOnly));
        IOMemoryMap *map=dev ? dev->map(options) : nullptr;
        if (dev) dev->release();
        if (!map || map->getLength()!=4096 || map->getPhysicalAddress()!=pa || !map->getVirtualAddress()) {
            if (map) map->release();
            return false;
        }
        pages[used++]={pa,reinterpret_cast<volatile uint32_t *>(map->getVirtualAddress()),map};
        return true;
    }
    volatile uint32_t *at(uint32_t base,unsigned off) {
        if (off>=4096 || (off&3)) return nullptr;
        for (unsigned i=0; i<used; ++i) if (pages[i].pa==base) return pages[i].va+off/4;
        return nullptr;
    }
    bool read(uint32_t base,unsigned off,uint32_t &v) {
        uint64_t esr=0;
        auto *reg=at(base,off);
        return reg && yoga_safe_mmio_rd32(reg,&v,&esr);
    }
    bool write(uint32_t base,unsigned off,uint32_t v) {
        if (base!=engine && !(base==votes && off==0x20)) return false;
        uint64_t esr=0;
        auto *reg=at(base,off);
        return reg && yoga_safe_mmio_wr32(reg,v,&esr);
    }
    void delay(unsigned us) { IODelay(us); }
    bool sensors() {
        for (unsigned i=0; i<banks; ++i)
            if (!add(tmBase(i)) || !add(srotBase(i))) return false;
        return true;
    }
    bool input() {
        return add(pin(0)) && add(pin(1)) && add(pin(3)) && add(pin(67)) &&
               add(functional) && add(ahb) && add(votes,true) && add(engine,true);
    }
};

static Mmio thermalIO, busIO;
static Bus<Mmio> bus;
static Endpoint ep[Ports];
static Translator decode[Ports];
static unsigned maxDC, latest, samples, usable, published, reported[Ports], delivered[Ports], drops, health;
static unsigned padMouse,padPrecision,padTwoTips,padScroll,precisionSelected;
// Only aggregate press/release transitions. Written by the input worker,
// sampled atomically by the existing desktop statistics worker.
struct ClickStats {
    unsigned rawDown,rawUp,left,right,released,neutral,failed;
};
static ClickStats clicks;
static uint64_t until;
// One poller. The desktop monitor uses atomic loads of shared counters.
// A reset acknowledgement is never a sample. No input contents are logged.
struct InputStats {
    unsigned polls, low, reads, idle, other, bad, reset, active;
};
static InputStats inputStats[Ports];
static uint8_t reportBuffer[reportMax];

static bool activity(Port p,const Output &out) {
    if (p==Pad) {
        for (unsigned k=0; k<out.count; ++k) if (out.bytes[k]) return true;
        return false;
    }
    if (out.bytes[0]) return true;
    for (unsigned k=2; k<8; ++k) if (out.bytes[k]>3) return true;
    return false;
}
static void inputStatus() {
    for (unsigned i=0; i<Ports; ++i) {
        const auto &s=inputStats[i];
        char line[192];
        int n=snprintf(line,sizeof line,
            "\nThena Input port=%u polls=%u low=%u reads=%u idle=%u other=%u bad=%u reset=%u active=%u\n",
            i,s.polls,s.low,s.reads,s.idle,s.other,s.bad,s.reset,s.active);
        for (int j=0; j<n && j<int(sizeof line)-1; ++j) yoga_bootlog_putc(line[j]);
    }
}

static inline unsigned load(const unsigned &x) {return __atomic_load_n(&x,__ATOMIC_ACQUIRE);}
static inline void set(unsigned &x,unsigned n) {__atomic_store_n(&x,n,__ATOMIC_RELEASE);}
static inline void inc(unsigned &x) {__atomic_add_fetch(&x,1u,__ATOMIC_RELAXED);}

// Both USB validation and the late display callback can finish first.
// Only the thread that observes the second prerequisite starts IOHID.
static unsigned joined, bridgeStage, monitoring, stopping;
static unsigned checks, retries, thirdPass, nearLimit, longWindows, longestUs, worstPoint;
static unsigned guardStrikes;
static bool lastHardFault;
static uint64_t firstCopyUs, publishedUs, lastActionUs;
// One writer (the monitor once armed). Never use telemetry for a safety decision.
static uint64_t lastCompleteUs;
static unsigned immediateReads, immediateFixed, missedAfterQuick, longestGapUs;
static unsigned recent1, recent2;
// Aggregate only successful desktop reads, never delay a safety shutdown
// for a diagnostic. The boot writer can read the four peaks as one word.
static uint64_t bankPeaks;
static unsigned warm60,warm62,risePeak;
static void recordHeat(const Thermal &t) {
    uint64_t peaks=__atomic_load_n(&bankPeaks,__ATOMIC_RELAXED);
    for(unsigned i=0;i<banks;++i) {
        unsigned shift=i*16;
        if(t.maxDC[i]>((peaks>>shift)&65535))
            peaks=(peaks&~(uint64_t(65535)<<shift))|(uint64_t(t.maxDC[i])<<shift);
    }
    if(t.high>=600)inc(warm60);
    if(t.high>=620)inc(warm62);
    unsigned old=load(recent1);
    if(old && t.high>old && t.high-old>load(risePeak))set(risePeak,t.high-old);
    __atomic_store_n(&bankPeaks,peaks,__ATOMIC_RELEASE);
}
static unsigned acceptedActive[Ports], afterCopy[Ports], refused[Ports];

// Merge accepted pad activity up to the next copy that changes the GOP.
// This bounds a software interval only. A concurrent animation may change
// other pixels. Do not retain a report, gesture, key or coordinates.
static uint64_t padSince,padSumUs,padPeakUs;
static unsigned fastPauses,padPairs,pad33,pad66;
static void startPadWindow() {
    uint64_t expected=0;
    __atomic_compare_exchange_n(&padSince,&expected,xhci_now_us(),false,
                                __ATOMIC_RELEASE,__ATOMIC_RELAXED);
}
static void finishPadWindow() {
    if(!__atomic_load_n(&padSince,__ATOMIC_ACQUIRE))return;
    const uint64_t from=__atomic_exchange_n(&padSince,0ull,__ATOMIC_ACQ_REL);
    const uint64_t to=xhci_now_us();
    if(!from || to<from)return;
    const uint64_t us=to-from;
    inc(padPairs);
    if(us>=33000)inc(pad33);
    if(us>=66000)inc(pad66);
    __atomic_fetch_add(&padSumUs,us,__ATOMIC_RELAXED);
    uint64_t peak=__atomic_load_n(&padPeakUs,__ATOMIC_RELAXED);
    while(us>peak && !__atomic_compare_exchange_n(&padPeakUs,&peak,us,false,
            __ATOMIC_RELEASE,__ATOMIC_RELAXED)) {}
}
static void padStatus() {
    dell_mt_status();
    char text[224];
    const uint64_t peak=__atomic_load_n(&padPeakUs,__ATOMIC_ACQUIRE);
    const auto sum=__atomic_load_n(&padSumUs,__ATOMIC_ACQUIRE);
    const unsigned slow=load(pad66),late=load(pad33);
    const int n=snprintf(text,sizeof text,
        "\nThena padtime fast=%u pairs=%u late33=%u late66=%u total_us=%llu peak_us=%llu\n",
        load(fastPauses),load(padPairs),late,slow,(unsigned long long)sum,(unsigned long long)peak);
    if(n>0 && n<int(sizeof text))dell_bootlog_row(text,unsigned(n));
    const int mode=snprintf(text,sizeof text,
        "\nThena padmode mouse=%u precision=%u two_tips=%u scroll=%u\n",
        load(padMouse),load(padPrecision),load(padTwoTips),load(padScroll));
    if(mode>0 && mode<int(sizeof text))dell_bootlog_row(text,unsigned(mode));
    const int buttons=snprintf(text,sizeof text,
        "\nThena Click raw_down=%u raw_up=%u left=%u right=%u released=%u neutral=%u failed=%u\n",
        load(clicks.rawDown),load(clicks.rawUp),load(clicks.left),load(clicks.right),
        load(clicks.released),load(clicks.neutral),load(clicks.failed));
    if(buttons>0 && buttons<int(sizeof text))dell_bootlog_row(text,unsigned(buttons));
}
// Wake sooner only after a new non-neutral pad submission past first GOP.
// No extra read unless the same existing active-low check requests it.
// The last two fresh validated readings can only disable this speedup.
static unsigned inputSleep(unsigned previous,unsigned &budget) {
    if(load(afterCopy[Pad])!=previous)budget=Safety::fastPollCount;
    if(!budget)return Safety::normalPollMs;
    const uint64_t last=__atomic_load_n(&lastCompleteUs,__ATOMIC_ACQUIRE);
    const uint64_t t=xhci_now_us();
    const unsigned a=load(recent1),b=load(recent2);
    if(shortCheck || !load(monitoring) || load(stopping) || !(load(usable)&(1u<<Pad)) ||
       !last || t<last || t-last>Safety::sampleFreshUs ||
       a<Safety::sensorMinDC || b<Safety::sensorMinDC ||
       a>=Safety::fastPollCeilingDC || b>=Safety::fastPollCeilingDC || load(latest)>=Safety::fastPollCeilingDC) {
        budget=0;return Safety::normalPollMs;
    }
    --budget;inc(fastPauses);return Safety::fastPollMs;
}

// The sampler alone writes the thermal band. A hotter band takes effect
// immediately. Step down one band only after sustained cooling.
// This never changes the actual TSENS limit, the acquisition or its cadence.
static unsigned paceBand,coolCount,paceRises,peakBand,paceTicks,paceLimited,paceSkipped;
static void updatePace(unsigned dc) {
    const unsigned desired=dc>=Safety::display4.fromDC ? 4u : dc>=Safety::display3.fromDC ? 3u :
                           dc>=Safety::display2.fromDC ? 2u : dc>=Safety::display1.fromDC ? 1u : 0u;
    const unsigned band=load(paceBand);
    if(desired>band) {
        coolCount=0;
        inc(paceRises);
        if(desired>load(peakBand))set(peakBand,desired);
        set(paceBand,desired);
        return;
    }
    const unsigned threshold=Safety::displayForBand(band).fromDC;
    if(!band || desired>=band || dc+Safety::coolMarginDC>threshold) {coolCount=0;return;}
    if(++coolCount>=Safety::coolSamples) {coolCount=0;set(paceBand,band-1);}
}

static uint64_t cutoffFor(uint64_t copy) {
    if (!runSeconds) return UINT64_MAX;
    const uint64_t start=until-uint64_t(runSeconds)*1000000;
    return !shortCheck && copy>start && copy<until ?
        copy+uint64_t(setupSeconds)*1000000 : until;
}
static uint64_t cutoff() {
    return cutoffFor(__atomic_load_n(&firstCopyUs,__ATOMIC_ACQUIRE));
}

static void signalReady(unsigned bit) {
    if (shortCheck) return;
    const unsigned previous=__atomic_fetch_or(&joined,bit,__ATOMIC_ACQ_REL);
    if (previous!=3 && (previous|bit)==3 && load(usable)) {
        set(bridgeStage,Launch);
        dell_hid_launch();
    }
}
static unsigned relativeMillis(uint64_t tick) {
    const uint64_t start=until-uint64_t(runSeconds)*1000000;
    if (!tick || tick<=start) return 0;
    return unsigned((tick-start)/1000);
}

static void bridgeStatus() {
    // Read subsets before their parent counters. Only one poller updates
    // them, and the monitor never waits for a stalled IOHID command gate.
    const unsigned postK=load(afterCopy[0]), postP=load(afterCopy[1]);
    const unsigned okK=load(acceptedActive[0]), okP=load(acceptedActive[1]);
    const unsigned activeK=load(inputStats[0].active), activeP=load(inputStats[1].active);
    const unsigned failK=load(refused[0]), failP=load(refused[1]);
    const unsigned readsK=load(inputStats[0].reads), readsP=load(inputStats[1].reads);
    const unsigned lowK=load(inputStats[0].low), lowP=load(inputStats[1].low);
    const uint64_t copy=__atomic_load_n(&firstCopyUs,__ATOMIC_ACQUIRE);
    const uint64_t attached=__atomic_load_n(&publishedUs,__ATOMIC_ACQUIRE);
    char line[352];
    int n=snprintf(line,sizeof line,
        "\nThena UI elapsed_ms=%u join=%u step=%u gop=%u copy_ms=%u hid_ms=%u polls=%u/%u low=%u/%u reads=%u/%u active=%u/%u accepted=%u/%u after=%u/%u refused=%u/%u\n",
        relativeMillis(xhci_now_us()),load(joined),load(bridgeStage),unsigned(copy!=0),
        relativeMillis(copy),relativeMillis(attached),load(inputStats[0].polls),load(inputStats[1].polls),
        lowK,lowP,readsK,readsP,activeK,activeP,okK,okP,postK,postP,failK,failP);
    if (n>0 && n<int(sizeof line)) dell_bootlog_row(line,unsigned(n));
}

// Aggregate health of completed acquisitions, independent of console output.
// Keep urgent shutdown free of disk I/O and extra diagnostic work.
static void setupStatus() {
    const uint64_t copy=__atomic_load_n(&firstCopyUs,__ATOMIC_ACQUIRE);
    const unsigned band=load(paceBand);
    const unsigned limited=load(paceLimited),ticks=load(paceTicks);
    char buf[232];
    const unsigned endMs=runSeconds ? relativeMillis(cutoffFor(copy)) : 0u;
    int n=snprintf(buf,sizeof buf,
        "\nThena setup boot_s=%u gui_s=%u end_ms=%u band=%u max=%u rises=%u ticks=%u limited=%u skipped=%u\n",
        runSeconds,setupSeconds,endMs,band,load(peakBand),
        load(paceRises),ticks,limited,load(paceSkipped));
    if(n>0 && n<int(sizeof buf))dell_bootlog_row(buf,unsigned(n));
}

static void coolingStatus(const char *phase) {
    char text[192];
    const uint64_t peaks=__atomic_load_n(&bankPeaks,__ATOMIC_ACQUIRE);
    const unsigned high=load(warm62);
    if(peaks) {
        const int m=snprintf(text,sizeof text,
            "\nThena heat peaks=%u/%u/%u/%u warm60=%u warm62=%u rise=%u\n",
            unsigned(peaks&65535),unsigned((peaks>>16)&65535),unsigned((peaks>>32)&65535),
            unsigned(peaks>>48),load(warm60),high,load(risePeak));
        if(m>0 && m<int(sizeof text))dell_bootlog_row(text,unsigned(m));
    }
    // Load subset counters before their parents. The sampler publishes
    // its timestamp last. The reader can reject an inconsistent snapshot.
    const unsigned deferred=load(missedAfterQuick);
    const unsigned fixed=load(immediateFixed);
    const unsigned probes=load(immediateReads);
    const uint64_t stamp=__atomic_load_n(&lastCompleteUs,__ATOMIC_ACQUIRE);
    const uint64_t now=xhci_now_us();
    const uint64_t age=stamp && now>=stamp ? now-stamp : 0;
    const int nr=snprintf(text,sizeof text,
        "\nThena pulse reads=%u fixed=%u pending=%u gap_us=%u age_us=%u latest=%u prior=%u\n",
        probes,fixed,deferred,load(longestGapUs),unsigned(age>0xffffffffu?0xffffffffu:age),
        load(recent1),load(recent2));
    if(nr>0 && nr<int(sizeof text)) dell_bootlog_row(text,unsigned(nr));
    const unsigned point=load(worstPoint);
    const int n=snprintf(text,sizeof text,
        "\nThena guard checks=%u retry=%u third=%u near=%u slow=%u longest_us=%u bank=%u point=%u\n",
        load(checks),load(retries),load(thirdPass),load(nearLimit),load(longWindows),load(longestUs),point/16,point%16);
    if(n>0 && n<int(sizeof text)) dell_bootlog_row(text,unsigned(n));
    const unsigned stop=phase[0]=='d'?1u:0u;
    const uint64_t copy=__atomic_load_n(&firstCopyUs,__ATOMIC_ACQUIRE);
    dell_boot_trail(relativeMillis(xhci_now_us()),load(maxDC),load(afterCopy[0]),load(afterCopy[1]),
                    relativeMillis(copy),stop);
}

// Aggregate statistics only, never raw reports, text, coordinates or modifiers.
// Use the same independent channel as the boot log writer after console handoff.
static void status(const char *phase) {
    if (!shortCheck && load(monitoring)) {
        if (phase[0]=='r' || phase[0]=='d') {padStatus();setupStatus();coolingStatus(phase);}
        bridgeStatus();
        ecStatus();
    }
    char line[224];
    int n=snprintf(line,sizeof line,
        "\nThena %s short=%u temp_dC=%u peak_dC=%u samples=%u bus=%u hw=%u hid=%u frames=%u/%u sent=%u/%u drop=%u\n",
        phase,unsigned(shortCheck),load(latest),load(maxDC),load(samples),load(health),load(usable),
        load(published),load(reported[0]),load(reported[1]),load(delivered[0]),load(delivered[1]),load(drops));
    if (n>0 && n<int(sizeof line)) dell_bootlog_row(line,unsigned(n));
}

static int32_t psci(uint32_t op,uint32_t arg) {
    register uint64_t r0 __asm__("x0")=op;
    register uint64_t r1 __asm__("x1")=arg;
    register uint64_t r2 __asm__("x2")=0;
    register uint64_t r3 __asm__("x3")=0;
    __asm__ volatile("smc #0" : "+r"(r0),"+r"(r1),"+r"(r2),"+r"(r3) ::
        "x4","x5","x6","x7","x8","x9","x10","x11","x12","x13","x14","x15","x16","x17","cc","memory");
    return int32_t(r0);
}

[[noreturn]] static void off(const char *why, bool flush=true) {
    set(stopping,1);
    if (shortCheck && (inputStats[0].polls || inputStats[1].polls)) inputStatus();
    status(why);
    if (flush) yoga_bootlog_critical();
    // Hamoa uses the same SMC conduit as ArmCpu. Never reset into a boot loop.
    // If firmware rejects SYSTEM_OFF, block this path and request manual power-off.
    (void)psci(0x84000008,0);
    printf("Thena: POWER OFF FAILED. Hold power button now.\n");
    for (;;) { __asm__ volatile("wfi" ::: "memory"); }
}

static bool measure(bool log) {
    Thermal t={};
    const bool rapid=!shortCheck && load(monitoring);
    const uint64_t start=xhci_now_us();
    uint64_t now=start;
    do {
        if (t.rounds) {
            IOSleep(Safety::retrySleepMs);
            now=xhci_now_us();
            if (now>=cutoff() || now-start>=Thermal::windowUs) break;
            t.retry(thermalIO);
        } else {
            t.sample(thermalIO,rapid);
        }
        now=xhci_now_us();
        if (t.high>load(maxDC)) {set(worstPoint,t.peakPoint); set(maxDC,t.high);}
        inc(samples);
    } while (t.retryable() && now<cutoff() && now-start<Thermal::windowUs);
    set(latest,t.high);
    // Check the elapsed time around the complete acquisition, including
    // scheduler delays and the last read. Unsigned subtraction fails closed.
    const uint64_t elapsed=now-start;
    const bool expired=elapsed>=Thermal::windowUs || (!rapid && now>=cutoff());
    const bool ok=t.safe() && !expired;
    lastHardFault=(t.fault!=0) || (t.rejected!=0) || (t.high>=emergencyDC) || !rapid;
    if (ok && !shortCheck) {
        if(rapid) {
            __atomic_fetch_add(&immediateReads,t.quickReads,__ATOMIC_RELAXED);
            __atomic_fetch_add(&immediateFixed,t.quickFixed,__ATOMIC_RELAXED);
            if(t.rounds>1)inc(missedAfterQuick);
            const uint64_t last=__atomic_load_n(&lastCompleteUs,__ATOMIC_ACQUIRE);
            if(last && now>=last && now-last>load(longestGapUs))
                set(longestGapUs,unsigned(now-last>0xffffffffu ? 0xffffffffu:now-last));
            recordHeat(t);
            updatePace(t.high);
            set(recent2,load(recent1));
            set(recent1,t.high);
            __atomic_store_n(&lastCompleteUs,now,__ATOMIC_RELEASE);
        }
        if(t.rounds>1)inc(retries);
        if(t.rounds>2)inc(thirdPass);
        if(t.high>=limitDC-20)inc(nearLimit);
        if(elapsed>=4000)inc(longWindows);
        if(elapsed>load(longestUs))set(longestUs,unsigned(elapsed));
        inc(checks);
    }
    const bool fatalStop=!ok && (lastHardFault || guardStrikes+1>=Safety::guardFailures);
    if (log || (!ok && (shortCheck || !load(monitoring)))) {
        for (unsigned i=0; i<banks; ++i)
            printf("Thena TSENS%u ver=%x ctrl=%x ready=%u valid=%x max_dC=%u fault=%u format_or_range=%u trdy=%u enabled=%x missing=%x scans=%u\n",
                i,t.version[i],t.ctrl[i],(t.ready>>i)&1,t.valid[i],t.maxDC[i],(t.fault>>i)&1,(t.rejected>>i)&1,
                (t.trdy>>i)&1,t.enabled(i),t.missing(i),t.rounds);
    }
    if (log || (!ok && (shortCheck || !load(monitoring))) || fatalStop) {
        // The independent writer avoids a console stall per retry row.
        for (unsigned r=0; r<t.rounds; ++r) {
            char line[160];
            const unsigned *h=t.holes[r];
            int n=snprintf(line,sizeof line,
                "\nThena TSENS-check round=%u/%u missing=%x/%x/%x/%x reads=%u window_us=%u expired=%u\n",
                r+1,t.rounds,h[0],h[1],h[2],h[3],t.reads,
                unsigned(elapsed>0xffffffffu ? 0xffffffffu : elapsed),unsigned(expired));
            for (int i=0; i<n && i<int(sizeof line)-1; ++i) yoga_bootlog_putc(line[i]);
        }
    }
    return ok;
}
static void guard() {
    if (runSeconds && xhci_now_us()>=cutoff()) off("deadline");
    if (!measure(false)) {
        if (lastHardFault || ++guardStrikes>=Safety::guardFailures)
            off(load(latest)>=limitDC ? "hot" : "sensor-loss",true);
    } else {
        guardStrikes=0;
    }
    if (runSeconds && xhci_now_us()>=cutoff()) off("deadline");
}
static void monitor(void *,wait_result_t) {
    for (;;) {
        guard();
        IOSleep(Safety::guardPeriodMs);
    }
}

using Send=bool (*)(unsigned,const uint8_t *,unsigned);

// Allow the device to settle after SET_POWER(ON), with a fresh thermal
// check before the next I2C operation.
static bool powerOn(Port p,unsigned &ons) {
    guard();
    if (!bus.powerOrReset(p,ep[p],false)) return false;
    ++ons;
    IOSleep(Safety::powerOnMs);
    guard();
    return true;
}

static bool startPort(Port p) {
    unsigned ons=0;
    if (!powerOn(p,ons) || !bus.powerOrReset(p,ep[p],true)) return false;
    // Observe a zero-length reset response, never treat it as an event.
    bool ack=false;
    unsigned n=0;
    const uint64_t deadline=xhci_now_us()+Safety::resetWindowUs;
    for (; n<Safety::resetPolls && xhci_now_us()<deadline && !bus.broken; ++n) {
        if (n%Safety::resetGuardPolls==0) guard();
        bool active=false;
        if (!bus.low(p,active)) break;
        if (active) {
            uint8_t buf[inputMax]={};
            if (!bus.transfer(p,nullptr,0,buf,ep[p].size)) break;
            if (!get16(buf)) { ack=true; break; }
        }
        IOSleep(Safety::resetPollMs);
    }
    printf("Thena HID reset port=%u ack=%u waits=%u stage=%u irq=%x\n",
        unsigned(p),unsigned(ack),n,unsigned(bus.stage),bus.last);
    if (!ack) return false;

    // Linux i2c-hid skips post-reset wake for ELAN. QTEC gets both
    // post-reset wake and the extra ON after enumeration (RE_POWER_ON).
    // These commands use only the HID command register checked above.
    guard();
    bool awake=p!=Keys || powerOn(p,ons);
    bool fetched=awake && bus.readReport(p,reportBuffer);
    ReportShape shape={};
    bool matches=fetched && shape.check(p,reportBuffer,ep[p].reportLen);
    bool ready=matches && (p!=Keys || powerOn(p,ons));
    if (ready && p==Pad && !shortCheck) {
        const bool selected=bus.selectPrecision(shape);
        // A missing feature or a clean rejection leaves mouse reports valid.
        ready=!bus.broken;
        set(precisionSelected,unsigned(ready && selected));
        printf("Thena PTP feature=%u selected=%u bus_ok=%u irq=%x\n",
            unsigned(shape.hasInputMode),unsigned(selected),unsigned(ready),bus.last);
    }
    printf("Thena HID layout port=%u fetched=%u id1bits=%u id84bits=%u match=%u ons=%u ready=%u stage=%u irq=%x\n",
        unsigned(p),unsigned(fetched),shape.id1,shape.id84,unsigned(matches),ons,unsigned(ready),
        unsigned(bus.stage),bus.last);
    return ready;
}

static void hardware() {
    const bool mapped=busIO.input();
    const bool opened=mapped && bus.open(busIO);
    set(health,mapped ? unsigned(bus.stage) : unsigned(Fault));
    printf("Thena GENI mapped=%u stage=%u pins=%x/%x/%x/%x vote=%x added=%x cbcr=%x rcg=%x proto=%x clk=%x scl=%x state=%x depth=%u\n",
        unsigned(mapped),load(health),bus.pins[0],bus.pins[1],bus.pins[2],bus.pins[3],bus.vote,bus.added,
        bus.s0,bus.parent,bus.proto,bus.clk,bus.scl,bus.state,bus.rxDepth);
    if (!opened) {
        printf("Thena GENI blocked ahb=%x/%x core=%x/%x disabled=%x sel=%x tx=%x rx=%x\n",
               bus.m,bus.s,bus.core,bus.twice,bus.disabled,bus.sel,bus.txLevel,bus.rxLevel);
        return;
    }
    // Read both descriptors before issuing the first HID command. A bad
    // descriptor cannot supply a command register or a read length.
    unsigned identified=0;
    for (unsigned i=0; i<Ports && !bus.broken; ++i) {
        guard();
        bool id=bus.identify(Port(i),ep[i]);
        printf("Thena HID port=%u verified=%u max=%u report=%u stage=%u irq=%x\n",
            i,unsigned(id),ep[i].size,ep[i].reportLen,unsigned(bus.stage),bus.last);
        if (id) identified|=1u<<i;
    }
    for (unsigned i=0; i<Ports && !bus.broken; ++i) {
        if (!(identified&(1u<<i))) continue;
        if (startPort(Port(i))) set(usable,load(usable)|(1u<<i));
    }
    if (bus.broken) set(usable,0);
    set(health,unsigned(bus.stage));
    printf("Thena HID usable=%u stage=%u irq=%x transfers=%u errors=%u\n",
           load(usable),load(health),bus.last,bus.done,bus.errors);
}

// ELAN 04f3:32fb has one physical switch in report 0x54. As on the
// Snapintosh Latitude port (X1EClickpad), classify only on the down edge.
// Our previously working two-button pointer owns that edge through release,
// even if the MT client changes state or a finger lifts during the drag.
struct Clickpad {
    enum : uint8_t { Primary=1, Secondary=2 }; // pointerDescriptor, Button 1/2
    bool raw, releasePending, relativeDown;
    uint8_t held, accepted;

    bool neutralize(Send send) {
        const uint8_t zero[pointerBytes]={};
        held=0;
        // Keep raw latched across a bad packet. A held switch must not
        // generate a second click when the next valid packet arrives.
        if (!send(Pad,zero,pointerBytes)) {
            releasePending=accepted!=0 || relativeDown;
            if (accepted) inc(clicks.failed);
            return false;
        }
        if (accepted) inc(clicks.neutral);
        accepted=0;
        relativeDown=false;
        releasePending=false;
        return true;
    }

    bool submit(Send send,Frame frame,Output out,bool native) {
        if (frame==Relative) {
            // Report 1 has actual left and right bits. Never reinterpret it
            // as a single-switch press or leave an old PTP drag stuck.
            raw=false;
            if ((accepted || releasePending) && !neutralize(send)) return false;
            held=0;
            if (!send(Pad,out.bytes,out.count)) return false;
            relativeDown=out.bytes[0]!=0;
            return true;
        }
        if (relativeDown && !neutralize(send)) return false;
        const bool down=out.bytes[0]!=0;
        if (raw!=down) {
            raw=down;
            if (down) {
                inc(clicks.rawDown);
                held=out.confidentTips>=2 ? Secondary : Primary;
            } else {
                inc(clicks.rawUp);
                held=0;
            }
        }
        if (releasePending) return false;
        const bool edge=held!=accepted;
        if (native) {
            // Native owns all motion, wheels and tap recognition. Supply
            // only the switch transitions, each with zero motion and wheel.
            if (!edge) return true;
            out={};
            out.count=pointerBytes;
        }
        out.bytes[0]=held;
        if (!send(Pad,out.bytes,out.count)) {
            if (edge) inc(clicks.failed);
            return false;
        }
        if (edge) {
            if (!held) inc(clicks.released);
            else inc(held==Secondary ? clicks.right : clicks.left);
            accepted=held;
        }
        return true;
    }
};
static Clickpad clickpad;

static void silence(unsigned i, Send send) {
    const uint8_t zero[sizeof(Output::bytes)]={};
    if (send && i==Pad) {
        (void)dell_mt_report(Invalid,nullptr,0,xhci_now_us());
        (void)clickpad.neutralize(send);
    } else if (send) (void)send(i,zero,outputBytes(i));
    decode[i].invalidate();
}
static void poll(Send send) {
    unsigned mask=load(usable);
    // A rejected up followed by a rejected neutral still needs a release,
    // even on an idle poll with no new interrupt. No busy wait or retry cap.
    if (send && clickpad.releasePending) (void)clickpad.neutralize(send);
    for (unsigned i=0; i<Ports; ++i) {
        if (!(mask&(1u<<i))) continue;
        const Port p=Port(i);
        const Send deliver=send && (load(published)&(1u<<i)) ? send : nullptr;
        bool active=false;
        if (!bus.low(p,active)) break;
        InputStats &s=inputStats[i];
        inc(s.polls);
        if (!active) {
            if (p==Pad && deliver) (void)dell_mt_report(NoEvent,nullptr,0,xhci_now_us());
            continue;
        }
        inc(s.low);
        uint8_t buf[inputMax]={};
        if (!bus.transfer(p,nullptr,0,buf,ep[i].size)) break;
        inc(s.reads);
        Output out={};
        auto frame=decode[i].convert(p,buf,ep[i].size,out);
        if (shortCheck) {
            if (frame==Invalid) ++s.bad;
            else if (frame==ResetDone) ++s.reset;
            else if (frame==NoEvent) {
                if (get16(buf)==0xffff) ++s.idle;
                else ++s.other;
            }
        }
        if (frame==NoEvent && p==Pad && deliver)
            (void)dell_mt_report(NoEvent,nullptr,0,xhci_now_us());
        if (frame==Invalid || frame==ResetDone) {
            inc(drops);
            silence(i,deliver);
            // Reset invalidates the verified endpoint configuration. An
            // invalid packet or a rejected report does not invalidate it.
            if (frame==ResetDone) mask &= ~(1u<<i);
        } else if (frame!=NoEvent) {
            if (frame==Relative) inc(padMouse);
            if (frame==Precision) {
                inc(padPrecision);
                if (decode[i].tracking && (buf[3]>>4)==2) inc(padTwoTips);
                if (out.bytes[5] || out.bytes[6]) inc(padScroll);
            }
            inc(reported[i]);
            const bool native=deliver && p==Pad && dell_mt_report(frame,buf,ep[i].size,xhci_now_us());
            const bool engaged=activity(p,out) || (native && (buf[3]>>4));
            if (engaged) {
                inc(s.active);
                if (shortCheck && load(s.active)==1)
                    printf("Thena INPUT %s ACTIVITY\n",i==Keys ? "KEYBOARD" : "TOUCHPAD");
            }
            // "after" measures non-neutral reports submitted after the first
            // successful GOP copy. It cannot establish cursor movement.
            const bool visible=engaged && __atomic_load_n(&firstCopyUs,__ATOMIC_ACQUIRE);
            if (deliver && !(p==Pad ? clickpad.submit(deliver,frame,out,native)
                                    : deliver(i,out.bytes,out.count))) {
                inc(refused[i]);
                inc(drops);
                silence(i,deliver);
            } else {
                if (deliver) {
                    inc(delivered[i]);
                    if (engaged) inc(acceptedActive[i]);
                    if (visible) {
                        inc(afterCopy[i]);
                        __atomic_store_n(&lastActionUs,xhci_now_us(),__ATOMIC_RELEASE);
                        if(p==Pad)startPadWindow();
                    }
                }
            }
        }
    }
    if (bus.broken) {
        for (unsigned i=0; i<Ports; ++i) if (mask&(1u<<i)) silence(i,(load(published)&(1u<<i)) ? send : nullptr);
        mask=0;
    }
    set(usable,mask);
    set(health,unsigned(bus.stage));
}

static void begin() {
    until=xhci_now_us()+uint64_t(runSeconds)*1000000;
    ecConfigure();
    const int32_t features=psci(0x8400000a,0x84000008);
    // The Dell GOP can leave the last few console lines outside the visible
    // area around the handoff. Put the notice above the HID details as well.
    if(!shortCheck) printf(timedDesktop
        ? "Thena: 180s to first picture, then 900s max. Boot continues after text stops. USB log enabled.\n"
        : "Thena: unlimited runtime (80C/85C thermal guard active). Boot continues after text stops. USB log enabled.\n");
    printf("Thena bench preflight=%u cutoff_dC=%u seconds=%u PSCI_OFF_features=%d\n",
        unsigned(shortCheck),limitDC,runSeconds,features);
    status("enter");
    yoga_bootlog_critical();
    if (features<0) off("off-unconfirmed");
    if (!thermalIO.sensors()) off("unmapped");
    if (!measure(true)) off(load(latest)>=limitDC ? "hot" : "invalid");
    status("measured");
    yoga_bootlog_critical();
    // Cover both the diagnostic flush and the transition to writable GENI.
    guard();
    hardware();
    status("probe");
    yoga_bootlog_critical();
    if (!load(usable)) off("no-input");
    if (shortCheck) {
        // Polling and decoding only, never deliver input before IOHIDFamily.
        unsigned n=0;
        guard();
        printf("*** INPUT NOW - TAP SHIFT TWICE, THEN SLIDE ONE FINGER ON TOUCHPAD ***\n");
        while (xhci_now_us()<until && load(usable)) {
            if (!(n%10)) guard();
            if (n && !(n%100)) { status("probe"); yoga_bootlog_critical(); }
            if (n==240 && (!inputStats[0].active || !inputStats[1].active))
                printf("*** INPUT NOW - TAP SHIFT, SLIDE ONE FINGER ON TOUCHPAD ***\n");
            poll(nullptr);
            IOSleep(10);
            ++n;
        }
        off(load(usable) ? "complete" : "stopped");
    }
    guard();
    thread_t thread=nullptr;
    if (kernel_thread_start(monitor,nullptr,&thread)!=KERN_SUCCESS) off("no-monitor");
    set(monitoring,1);
    thread_deallocate(thread);
    printf("Thena: Opening Data before launchd. The screen may stay still during initialization.\n");
    ecLaunch();
}
} // namespace Thena

extern "C" void dell_bench_verify(void);
extern "C" void dell_bench_verify(void) {
    if (Thena::shortCheck || !Thena::load(Thena::usable) || !Thena::load(Thena::monitoring))
        Thena::off("log-unavailable",false);
    Thena::signalReady(1);
}
extern "C" void dell_hid_start(void);
extern "C" void dell_hid_start(void) { Thena::signalReady(2); }
extern "C" void dell_hid_checkpoint(Thena::HidStage);
extern "C" void dell_hid_checkpoint(Thena::HidStage stage) {
    Thena::set(Thena::bridgeStage,unsigned(stage));
}
extern "C" void dell_pad_paint(void);
extern "C" void dell_pad_paint(void) {
    if(!Thena::shortCheck)Thena::finishPadWindow();
}
extern "C" void dell_gop_copy(void);
extern "C" void dell_gop_copy(void) {
    if (Thena::shortCheck || Thena::load(Thena::stopping)) return;
    const uint64_t t=xhci_now_us();
    if (Thena::runSeconds && t>=Thena::until) return;
    uint64_t expected=0;
    __atomic_compare_exchange_n(&Thena::firstCopyUs,&expected,t,false,
                                __ATOMIC_RELEASE,__ATOMIC_RELAXED);
}
extern "C" bool dell_precision_ready(void);
extern "C" bool dell_precision_ready(void) { return Thena::load(Thena::precisionSelected)!=0; }
extern "C" unsigned dell_input_mask(void);
extern "C" unsigned dell_input_mask(void) { return Thena::shortCheck ? 0u : Thena::load(Thena::usable); }
extern "C" void dell_input_pump(unsigned mask,Thena::Send send);
extern "C" void dell_input_pump(unsigned mask,Thena::Send send) {
    if (Thena::shortCheck || !send) return;
    mask &= dell_input_mask();
    if (mask) {
        __atomic_store_n(&Thena::publishedUs,xhci_now_us(),__ATOMIC_RELEASE);
        Thena::set(Thena::published,mask);
        dell_hid_checkpoint(Thena::Running);
    }
    unsigned budget=0;
    while ((dell_input_mask() || Thena::clickpad.releasePending) && !Thena::load(Thena::stopping)) {
        const unsigned previous=Thena::load(Thena::afterCopy[Thena::Pad]);
        Thena::poll(send);
        IOSleep(Thena::inputSleep(previous,budget));
    }
    if (!dell_input_mask()) dell_hid_checkpoint(Thena::LostInput);
}
// Unlike the optional VSync client, the Dell GPU-completed queue is active
// during Setup Assistant. Cap *admission*, not the panel. Cooling policy and
// this reader share only atomics. The extra idle cap never speeds up a band.
extern "C" unsigned dell_submit_us(void);
extern "C" unsigned dell_submit_us(void) {
    using namespace Thena;
    if(shortCheck || !load(monitoring))return 0;
    const uint64_t last=__atomic_load_n(&lastCompleteUs,__ATOMIC_ACQUIRE);
    const uint64_t action=__atomic_load_n(&lastActionUs,__ATOMIC_ACQUIRE);
    const uint64_t now=xhci_now_us();
    if(load(stopping) || !last || now<last || now-last>Safety::sampleFreshUs)return Safety::display4.idleUs;
    const auto band=Safety::displayForBand(load(paceBand));
    const bool interactive=action && now>=action && now-action<Safety::interactiveUs;
    const unsigned active=(band.divisor*1000000u+Safety::tickHz-1u)/Safety::tickHz;
    return interactive || active>band.idleUs ? active : band.idleUs;
}
// Keep the optional software VSync hint for clients that register for it.
// No panel programming, EC, PMIC, fan or clock register access.
extern "C" unsigned dell_setup_divisor(void);
extern "C" unsigned dell_setup_divisor(void) {
    using namespace Thena;
    if(shortCheck || !load(monitoring))return 1;
    const uint64_t last=__atomic_load_n(&lastCompleteUs,__ATOMIC_ACQUIRE);
    const uint64_t t=xhci_now_us();
    const unsigned div=load(stopping) || !last || t<last || t-last>Safety::sampleFreshUs ?
        Safety::display4.divisor : Safety::displayForBand(load(paceBand)).divisor;
    inc(paceTicks);
    if(div>Safety::displayBase.divisor)inc(paceLimited);
    __atomic_fetch_add(&paceSkipped,div-1,__ATOMIC_RELAXED);
    return div;
}
// Only the ordinary root READ(10) data phase consumes this hint. Never let
// a reader touch the sensors, change a deadline, or wait for the monitor.
// Hold a hotter setting across the next sample to avoid rapid oscillation.
extern "C" unsigned dell_root_interval_us(void);
extern "C" unsigned dell_root_interval_us(void) {
    using namespace Thena;
    if (shortCheck || !load(monitoring) || load(stopping)) return 0;
    const unsigned a=load(latest), b=load(recent2);
    const unsigned dc=a>b ? a:b;
    return Safety::rootIntervalUs(dc);
}
// Preserve the short startup windows. At the end of the setup window
// collect closer snapshots on the dedicated USB worker, never on the guard.
extern "C" bool dell_snapshot_burst(void);
extern "C" bool dell_snapshot_burst(void) {
    if(Thena::shortCheck || !Thena::load(Thena::monitoring) || Thena::load(Thena::stopping)) return false;
    const unsigned ms=Thena::relativeMillis(xhci_now_us());
    const unsigned end=Thena::runSeconds ? Thena::relativeMillis(Thena::cutoff()) : 0u;
    return (ms>=28000 && ms<46000) || (ms>=54000 && ms<74000) ||
           (ms>=108000 && ms<140000) || (end && ms<end && end-ms<=8000);
}
// Set once before storage starts. The first GOP copy cannot extend the Data budget.
extern "C" uint64_t dell_bench_origin(void);
extern "C" uint64_t dell_bench_origin(void) {
    return Thena::until-uint64_t(Thena::runSeconds)*1000000;
}
extern "C" void dell_bench_start(void);
extern "C" void dell_wifi_observe(void);
extern "C" void dell_bench_start(void) {
    Thena::begin();
    if (!Thena::shortCheck && Thena::load(Thena::monitoring) && !Thena::load(Thena::stopping))
        dell_wifi_observe();
}
extern "C" void dell_bench_status(void);
extern "C" void dell_bench_status(void) {
    if (!Thena::load(Thena::stopping)) Thena::status("run");
}

// EC worker implementation. The monitor only snapshots atomics.
namespace {
using namespace Thena;
struct EcIO : Mmio {
    static constexpr bool validStmpHeader(uint32_t value) {
        const unsigned ch=(value>>16)&0xffu;
        return (value&0xff00ffffu)==0x020020fbu &&
               ch>=EcBus<EcIO>::stmpPrimaryChannel && ch<=EcBus<EcIO>::stmpAuxLast;
    }
    bool write(uint32_t base,unsigned reg,uint32_t value) {
        if (base==votes) {
            if (reg!=0x20 || (value&0x83c0u)!=0x83c0u) return false;
            volatile uint32_t *p=at(base,reg);
            uint64_t esr=0;
            return p && yoga_safe_mmio_wr32(p,value,&esr);
        }
        if (base!=ecEngine) return false;
        switch (reg) {
        case 0x48: if (value!=EcBus<EcIO>::dsdtClk) return false; break;
        case 0x278: if (value!=EcBus<EcIO>::dsdtScl) return false; break;
        case 0xe1c: if (value&4u) return false; break;
        case 0x254: if (value!=0) return false; break;
        case 0x260: case 0x284: if (value!=0x7f8feu) return false; break;
        case 0x264: case 0x288: if (value!=0xffefeu) return false; break;
        case 0x26c: if (value!=3 && value!=6) return false; break;
        case 0x270: if (value!=3) return false; break;
        case 0x604: if (value!=4 && value!=2) return false; break;
        case 0x618: if (!value || (value&~EcBus<EcIO>::clearable)) return false; break;
        case 0x600:
            if (value!=((1u<<27)|(0x3bu<<9)) &&
                value!=((1u<<27)|(0x3bu<<9)|4u) &&
                value!=((2u<<27)|(0x3bu<<9))) return false;
            break;
        case 0x700:
            if (value!=0x22fbu && !validStmpHeader(value) &&
                !(value>=Safety::stmpMinDC && value<=Safety::stmpMaxDC) && value>0xffu) return false;
            break;
        default: return false;
        }
        volatile uint32_t *p=at(base,reg);
        uint64_t esr=0;
        return p && yoga_safe_mmio_wr32(p,value,&esr);
    }
    void close() { while (used) pages[--used].map->release(); }
};
unsigned ecMode, ecLaunched;
EcSnapshot snapshot;

const char *ecModeName(unsigned m) {
    return m==unsigned(EcMode::Active) ? "active" :
           m==unsigned(EcMode::ObserveOnly) ? "observe" : "off";
}
void ecInit(const char *state,const char *why,const EcBus<EcIO> &b) {
    char row[416];
    const int n=snprintf(row,sizeof row,
        "\nThena ec init=%s reason=%s mode=%s pins=%x/%x vote=%x added=%x s5=%x parent=%x proto=%x clk=%x scl=%x irq=%x en=%x e1c=%x state=%x depth=%u/%u gran=%x tx=%x/%x rx=%x/%x width=%u\n",
        state,why,ecModeName(load(ecMode)),b.mux[0],b.mux[1],b.vote,b.added,b.s5,b.parent,b.proto,b.clk,b.scl,
        b.irq,b.mask,b.wrapper,b.state,b.txDepth,b.rxDepth,b.gran,b.tx0,b.tx1,b.rx0,b.rx1,b.width);
    if (n>0 && n<int(sizeof row)) dell_bootlog_row(row,unsigned(n));
}
void ecWorker(void *,wait_result_t) {
    EcIO io={};
    EcBus<EcIO> bus={};
    EcReport v={};
    v.mode=load(ecMode);
    bool initial=true;
    while (!load(stopping) && !v.broken) {
        EcResult openRes=bus.open(io);
        const char *openWhy=bus.reason;
        const unsigned before=bus.state;
        uint64_t now=xhci_now_us();
        if (load(stopping)) break;
        bool stepBusy=false, stepBlocked=false;
        if (openRes!=EcResult::Sample) {
            v.recordOpenFailure(openRes);
            stepBusy=(openRes==EcResult::Occupied);
            stepBlocked=(openRes!=EcResult::Occupied);
        } else {
            bool didTemp=false;
            const unsigned soc=load(latest);
            if (v.mode==unsigned(EcMode::Active) && !v.stmpDisabled && soc>=Safety::sensorMinDC) {
                const unsigned clamped=soc<Safety::stmpMinDC ? Safety::stmpMinDC :
                    (soc>Safety::stmpMaxDC ? Safety::stmpMaxDC : soc);
                EcResult tr=bus.sendTemp(clamped);
                now=xhci_now_us();
                v.recordTemp(tr,clamped,now);
                didTemp=true;
                if (tr==EcResult::Occupied) stepBusy=true;
                else if (tr==EcResult::Blocked) stepBlocked=true;
                else if (tr==EcResult::Sample) {
                    const unsigned auxDC=EcBus<EcIO>::boardTempDC(clamped);
                    for (unsigned ch=EcBus<EcIO>::stmpAuxFirst;
                         ch<=EcBus<EcIO>::stmpAuxLast && !load(stopping) && !v.broken && !stepBusy && !stepBlocked;
                         ++ch) {
                        if (v.auxDisabledMask & (1u<<ch)) continue;
                        io.delay(Safety::ecFrameGapUs);
                        bus.rearm();
                        EcResult ar=bus.sendTempChannel(ch,auxDC);
                        now=xhci_now_us();
                        v.recordAuxTemp(ch,ar,now);
                        if (ar==EcResult::Occupied) stepBusy=true;
                        else if (ar==EcResult::Blocked) stepBlocked=true;
                    }
                }
            }
            if (!load(stopping) && !v.broken && !stepBusy && !stepBlocked && !v.rfanDisabled) {
                if (didTemp) {
                    io.delay(Safety::ecFrameGapUs);
                    bus.rearm();
                }
                unsigned bytes=0;
                EcResult qr=bus.query(bytes);
                if (v.mode==unsigned(EcMode::Active) && didTemp && !v.broken &&
                    qr==EcResult::Fatal && !bus.controls &&
                    !(bus.lastIrq & (EcBus<EcIO>::errors & ~(EcBus<EcIO>::nack | EcBus<EcIO>::failure)))) {
                    bool free=false;
                    if (bus.idle(free) && free) qr=EcResult::Invalid;
                }
                now=xhci_now_us();
                v.record(qr,bytes,now);
                if (qr==EcResult::Occupied) stepBusy=true;
                else if (qr==EcResult::Blocked) stepBlocked=true;
            }
        }
        snapshot.publish(v);
        if (initial && (!stepBusy || v.broken)) {
            const bool ready=(openRes==EcResult::Sample) && !stepBusy && !stepBlocked;
            const unsigned after=bus.state;
            if (ready) bus.state=before;
            ecInit(ready?"ok":"blocked",ready?openWhy:bus.reason,bus);
            bus.state=after;
            initial=false;
        }
        if (v.broken) {
            char row[160];
            const int n=snprintf(row,sizeof row,
                "\nThena ec stop reason=%s irq=%x state=%x controls=%x busy=%u\n",
                bus.reason,bus.lastIrq,bus.state,bus.controls,v.busy);
            if (n>0 && n<int(sizeof row)) dell_bootlog_row(row,unsigned(n));
            break;
        }
        // One period from completion, including after a skip. No catch-up burst.
        do { IOSleep(Safety::ecPeriodMs); } while (!load(stopping) && xhci_now_us()-now<Safety::ecPeriodUs);
    }
    io.close();
    thread_terminate(current_thread());
}
}
static void ecConfigure() {
    Thena::set(ecMode,0);
    Thena::set(ecLaunched,0);
    if (Thena::shortCheck) {
        ecInit("off","disabled",{});
        return;
    }
    char arg[16]={};
    if (PE_parse_boot_arg_str("thena-ec",arg,sizeof arg) && arg[0]=='0' && !arg[1]) {
        ecInit("off","disabled",{});
        return;
    }
    if (PE_parse_boot_arg_str("thena-rfan",arg,sizeof arg) && arg[0]=='1' && !arg[1]) {
        Thena::set(ecMode,unsigned(Thena::EcMode::ObserveOnly));
        return;
    }
    Thena::set(ecMode,unsigned(Thena::EcMode::Active));
}
static void ecLaunch() {
    if (!Thena::load(ecMode) || Thena::load(Thena::stopping)) return;
    if (__atomic_exchange_n(&ecLaunched,1u,__ATOMIC_ACQ_REL)) return;
    thread_t t=nullptr;
    if (kernel_thread_start_priority(ecWorker,nullptr,20,&t)!=KERN_SUCCESS) {
        ecInit("blocked","thread",{});
        return;
    }
    thread_deallocate(t);
}
void dellEcRootsReady();
void dellEcRootsReady() {
    if (yogaRootsReady()) ecLaunch();
}
static void ecStatus() {
    const unsigned m=Thena::load(ecMode);
    if (!m) return;
    Thena::EcReport v={};
    if (!snapshot.copy(v)) return;
    const uint64_t now=xhci_now_us();
    const uint64_t ref=v.lastOkUs ? v.lastOkUs : v.stamp;
    const unsigned age=ref && now>=ref ? unsigned((now-ref)/1000) : 0;
    const bool fresh=v.fresh(now);
    const unsigned valid=fresh ? v.valid : 0u;
    const unsigned rpm=valid ? v.rpm : 0u;
    char row[256];
    int n=snprintf(row,sizeof row,
        "\nThena ec mode=%u sel=0 valid=%u rpm=%u peak=%u raw=%06x ok=%u err=%u stmp_ok=%u stmp_err=%u soc_dC=%u age_ms=%u broken=%u rx_valid=%u\n",
        v.mode ? v.mode : m,valid,rpm,v.peak,fresh?v.raw:0u,v.ok,v.err,v.stmpOk,v.stmpErr,v.socDC,age,v.broken,unsigned(fresh));
    if (n>0 && n<int(sizeof row)) dell_bootlog_row(row,unsigned(n));
}
extern "C" void dell_request_stop(void);
extern "C" void dell_request_stop(void) {
    Thena::set(Thena::stopping,1);
}
