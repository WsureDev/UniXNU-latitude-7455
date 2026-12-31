// SPDX-License-Identifier: MIT
// Host-only test. The wrapper substitutes a clock and masks the ARM-only IRQ hook.
#include "yoga-worker-mock.h"
#include "transport.cpp"
extern "C" unsigned yoga_paced_opens(void) { return 23; }
#include "YogaBootLog.cpp"
// This harness emulates storage only. Sensors and GENI run in dell-thena.cpp.
extern "C" uint64_t dell_bench_origin(void) {return 0;}
void dellEcRootsReady() {assert(yogaRootsReady());}
extern "C" void dell_bench_verify(void) {}
extern "C" void dell_bench_start(void) {}
static bool burst;
static unsigned sleptMs, extra;
extern "C" bool dell_snapshot_burst(void) {return burst;}
extern "C" void dell_bench_status(void) {
    if (burst) {++extra; yoga_bootlog_putc('p');}
}
extern "C" void dell_display_status(void) {}

static unsigned displayReports, powerReports, pulses;
extern "C" {
void yoga_display_report() { ++displayReports; }
void yoga_gpu_power_report() { ++powerReports; }
bool yoga_gpu_cx_probe() {
    const uint64_t rep = progress >> 8;
    assert((progress & 255ULL) == 21ULL && rep >= 2ULL && rep <= 15ULL);
    if (rep < 15ULL) return false; // Simulate 55s persistent Data replay before YogaAdrenoPlatform/FB ready.
    ++pulses;
    return true;
}
volatile uint64_t native_data_io_reads, native_data_io_writes, native_ram_block_failures;
volatile uint64_t ml_cpu_up_processors = 4095;
volatile uint32_t armcpu_core_timer[12], armcpu_core_sgi[12], armcpu_cpu_init_completed;
}
static uint8_t media[kFileBlocks * 4096], dma[kChunkBytes];
static unsigned ticks, syncs, sampled;
static bool fail;
void unlockDMA() { releaseBus(); }
bool PE_parse_boot_argn(const char *, void *, unsigned) { return false; }
bool PE_parse_boot_arg_str(const char *, char *, unsigned) { return false; }
int kernel_thread_start(void (*)(void *, int), void *, void **) { return 1; }
void thread_deallocate(void *) { abort(); }
int yoga_usb_msc_start(yoga_usb_msc *, uintptr_t, uint8_t *, uint64_t, uint64_t) { return 1; }
int yoga_usb_msc_read(yoga_usb_msc *, uint32_t lba, uint32_t sectors) {
    assert(lba >= 8 && sectors <= 128 && lba + sectors <= sizeof(media) / 512);
    if (fail) return 1;
    memcpy(dma, media + lba * 512, sectors * 512);
    return 0;
}
extern "C" unsigned dell_root_interval_us(void) { return 250; }
static unsigned rootFetches;
int yoga_usb_msc_root_read(yoga_usb_msc *msc, uint32_t lba, uint32_t sectors, unsigned interval) {
    assert(busy && interval==250);
    ++rootFetches;
    return yoga_usb_msc_read(msc, lba, sectors);
}
int yoga_usb_msc_write(yoga_usb_msc *, uint32_t lba, uint32_t sectors) {
    assert(busy && lba >= 8 && sectors <= 128 && lba + sectors <= sizeof(media) / 512);
    if (fail) return 1;
    memcpy(media + lba * 512, dma, sectors * 512);
    return 0;
}
int yoga_usb_msc_sync(yoga_usb_msc *) { ++syncs; return 0; }

struct Finished {};
void IOSleep(unsigned ms) {
    if (burst) {
        assert(!busy && ms>=500 && ms<=2000 && !(ms%500));
        sleptMs+=ms;
        return;
    }
    if (ms != 2000) {
        ++sampled;
        assert(ms == (sampled < 46 ? 4000u : 20000u));
        assert(progress == (uint64_t(sampled) << 8));
        if (sampled == 46) assert(collecting && maps == 4 && reads == 46 * 33);
        if (sampled == 61) throw Finished{};
        return;
    }
    assert(ms == 2000 && !busy);
    if (ticks == 90) {
        // Simulate a sampler stuck inside the first slow CPU0 print.
        yogaSampleProgress(46, 11);
        yoga_critical_stage(173, 1);
        assert(queued == 91 && syncs == 182);
    }
    if (ticks == 94) {
        assert(queued == 95 && syncs == 190);
        yoga_critical_stage(173, 2);
    }
    if (ticks == 112) yoga_critical_stage(173, 3);
    if (++ticks == 241) throw Finished{};
    yoga_bootlog_putc('x');
}

int main(int argc, char **argv) {
    assert(argc == 2);
    // The new journal must be entirely after the final occupied log
    // cluster, outside GPT tail sectors, and use exactly the known layout.
    constexpr uint64_t first=38357248, last=120829952-8388608;
    auto valid=[](uint64_t at){
        return setupDataSpan(at,120831998,4235008,38348544,38348800,1027);
    };
    assert(valid(first) && valid(last));
    assert(!valid(0) && !valid(38348544) && !valid(38348800));
    assert(!valid(first-256) && !valid(first-8) && !valid(first+8));
    assert(!valid(last+256) && !valid(UINT64_MAX-255));
    assert(!setupDataSpan(first,120831999,4235008,38348544,38348800,1027));
    assert(!setupDataSpan(first,120831998,4235008,38348545,38348800,1027));
    assert(!setupDataSpan(first,120831998,4235008,38348544,38348801,1027));
    assert(!setupDataSpan(first,120831998,4235008,38348544,38348800,1028));
    constexpr uint64_t jLba=38357760, storeFirst=46746368, storeLast=120829952-33554432;
    auto validStore=[](uint64_t sAt){
        return setupStoreSpan(sAt,jLba,120831998,4235008,38348544,38348800,1027);
    };
    assert(validStore(storeFirst) && validStore(storeLast));
    assert(!validStore(jLba) && !validStore(storeFirst-256) && !validStore(storeFirst+8) && !validStore(storeLast+256));
    dellDataStatus(2,503);
    dellDataStatus(2,721);
    assert(setupDataState==((2ull<<56)|(503ull<<28)|721));
    dellDataStatus(3,721);dellDataStatus(2,909);
    assert(setupDataState==((3ull<<56)|(503ull<<28)|721));
    setupDataState=0;
    dellDataStatus(4,500001);
    dellDataStatus(4,4190209);
    assert(setupDataState==((4ull<<56)|(500001ull<<28)|4190209));
    setupDataState=0;
    storage.buffer = dma;
    logBlocks = kFileBlocks;
    ready = true;
    static uint8_t stage[kChunkBytes];
    transfer = stage;
    uint32_t blocks = kFileBlocks;
    memcpy(media, "YOGALOG1", 8);
    memcpy(media + 24, &blocks, 4);
    deny = true; // Simulate constant contention on the opportunistic path.
    yoga_bootlog_putc('x');
    try { worker(nullptr, 0); } catch (Finished &) {}
    assert(yogaWriterProgress() == (240ull << 8));
    assert(ticks == 241 && sampled == 0 && reads == 0);
    assert(yogaCriticalPending());
    yoga_critical_stage(0,0);
    assert(!yogaCriticalPending());
    try { sampler(nullptr, 0); } catch (Finished &) {}
    assert(ticks == 241 && collecting && maps == 4 && reads == 61 * 33);
    assert(displayReports == 34 && powerReports == 11 && pulses == 1);
    assert(queued == 145 && tries == 0 && syncs == 290);
    assert(!yogaUsbLogLock(false) && tries == 1);
    quietVideo = true;
    assert(dell_video_quiet());
    assert(claimBus() && !yoga_bootlog_panic());
    assert(busy && pauses == 100 && tries == 1);
    assert(!dell_video_quiet());
    unlockAt = pauses + 3;
    fail = true;
    assert(!yoga_bootlog_panic() && !busy && pauses == unlockAt);
    fail = false;
    for (char ch : "\nYoga first panic: host sample\n") yoga_bootlog_putc(ch);
    assert(yoga_bootlog_panic() && yoga_bootlog_panic());
    assert(syncs == 292 && !busy && panicSaved);
    FILE *out = fopen(argv[1], "wb");
    assert(out && fwrite(media, 1, sizeof(media), out) == sizeof(media));
    assert(fclose(out) == 0);

    // Exercise the on-media summary via the writer and actual CRC reader.
    // The public fixture above keeps its original two valid generations.
    assert(nextSequence == 147);
    panicSaved = deny = false;
    firstSequence = nextSequence;
    quietVideo = true;
    dell_boot_trail(65000, 646, 0, 39, 60343, 0);
    assert(save(false) && dell_video_quiet());
    Snapshot snap = {};
    memcpy(&snap, media + 4096, sizeof(snap));
    assert(snap.sequence == 147 && validSnapshot(1, snap));
    assert(!history[0].first && history[1].first == 147 && history[1].pad == 39);
    assert(history[1].peak == 646 && history[1].copy == 60343 && !history[1].stop);
    history[1] = {};
    snap.crc ^= 1;
    assert(!validSnapshot(1, snap) && !history[1].first);
    snap.crc ^= 1;
    fail = true;
    assert(!validSnapshot(1, snap) && !history[1].first);
    fail = false;
    ++snap.total;
    assert(validSnapshot(1, snap) && !history[1].first);
    // Root-only pacing. Log reads, writes and panic records above never go
    // through the new entry point, even with a permanently denied try-lock.
    assert(!rootFetches);
    storageReady=true;
    firstSector=8;
    endSector=sizeof(media)/512;
    uint8_t destination[4096];
    assert(yogaUsbRead4k(0,0,1,destination)==kIOReturnBadArgument && !rootFetches);
    assert(yogaUsbRead4k(0,1,1,destination)==kIOReturnSuccess && rootFetches==1 && !busy);
    assert(!memcmp(destination,media+4096,sizeof destination));
    fail=true;
    assert(yogaUsbRead4k(0,1024,1,destination)==kIOReturnIOError && rootFetches==2 && !busy);
    fail=false;
    // The dedicated worker can queue even when try-lock is continuously
    // denied. An actual I/O failure stops the burst without a retry loop.
    burst=true;
    const unsigned normal=queued;
    sleepToNextTick();
    assert(sleptMs==2000 && extra==3 && queued==normal+3 && nextSequence==151 && extraSaved==3);
    deny=true;
    sleepToNextTick();
    assert(sleptMs==4000 && extra==6 && queued==normal+6 && nextSequence==154 && extraSaved==6);
    deny=false;fail=true;
    sleepToNextTick();
    assert(sleptMs==6000 && extra==7 && queued==normal+7 && nextSequence==154 && !busy && extraSaved==6);
    assert(rootFetches==2);
    burst=fail=false;
}
