// SPDX-License-Identifier: MIT
// Host-only test. The wrapper substitutes a clock and masks the ARM-only IRQ hook.
#include "yoga-worker-mock.h"
#include "transport.cpp"
#include "YogaKeyTrace.h"
YogaKeyTrace yogaKeyTrace;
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
// The real transport sees only the requested anchor pages during this test.
// Reject all unexpected LBAs instead of allocating a mock image of the drive.
static const char *v1Arg, *v2Arg;
static constexpr uint32_t testStoreLba = Layout::kAfterJournalLba;
static constexpr uint32_t testStorePages = Layout::kPagesPerCluster;
static constexpr uint32_t testCluster = (testStoreLba - Layout::kHeapLba) / Layout::kSectorsPerCluster;
static uint32_t corruptLba, corruptByte, anchorReads;
bool PE_parse_boot_argn(const char *name, void *p, unsigned n) {
    if ((!v1Arg && !v2Arg) || strcmp(name, "yoga-data-lba")) return false;
    const uint64_t lba = Layout::kJournalLba;
    assert(n == sizeof(lba));
    memcpy(p, &lba, n);
    return true;
}
bool PE_parse_boot_arg_str(const char *name, char *p, unsigned n) {
    if (!v1Arg && !v2Arg) return false;
    const char *value = !strcmp(name, "ydc") ? v1Arg : !strcmp(name, "yd2") ? v2Arg :
                        !strcmp(name, "yoga-data-id") ? "00000000000000000000000000000000" :
                        !strcmp(name, "yoga-data-lba") ? "38357760" : nullptr;
    if (!value) return false;
    snprintf(p, n, "%s", value);
    return true;
}
int kernel_thread_start(void (*)(void *, int), void *, void **) { return 1; }
void thread_deallocate(void *) { abort(); }
int yoga_usb_msc_start(yoga_usb_msc *, uintptr_t, uint8_t *, uint64_t, uint64_t) { return 1; }
int yoga_usb_msc_read(yoga_usb_msc *, uint32_t lba, uint32_t sectors) {
    if (v1Arg || v2Arg) {
        assert(busy && sectors == Layout::kSectorsPerPage);
        const bool v1 = lba == Layout::kStoreV1Lba || lba == Layout::kAfterV1Lba - sectors;
        assert(v1 || lba == testStoreLba || lba == testStoreLba + (testStorePages-1)*sectors);
        ++anchorReads;
        StoreAnchor h{};
        memcpy(h.magic, v1 ? "YOGADST1" : "YOGADST2", 8);
        h.pages = v1 ? Layout::kStoreV1Blocks : testStorePages;
        h.cluster = v1 ? 0 : testCluster;
        memset(dma, 0, Layout::kPageBytes);
        memcpy(dma, &h, sizeof(h));
        if (corruptLba == lba) dma[corruptByte] ^= 1;
        return 0;
    }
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
    if (v2Arg) {
        assert(busy && lba > testStoreLba && sectors &&
               lba + sectors <= testStoreLba + (testStorePages - 1) * Layout::kSectorsPerPage);
        return 0;
    }
    assert(busy && lba >= 8 && sectors <= 128 && lba + sectors <= sizeof(media) / 512);
    if (fail) return 1;
    memcpy(media + lba * 512, dma, sectors * 512);
    return 0;
}
int yoga_usb_msc_sync(yoga_usb_msc *) { ++syncs; return 0; }

static void testStoreTransport() {
    using namespace DellStoreLayout;
    const uint32_t before = (kStoreV1Lba - kAfterJournalLba) / kSectorsPerPage;
    const uint32_t after = (kDataEndLba - kAfterV1Lba) / kSectorsPerPage;
    assert(validV2Extent(kAfterJournalLba, before) && validV2Extent(kAfterV1Lba, after));
    assert(!validV2Extent(kAfterJournalLba, before + kPagesPerCluster));
    assert(!validV2Extent(kAfterV1Lba, after + kPagesPerCluster));
    assert(!validV2Extent(kAfterJournalLba, before - 1));
    assert(!validV2Extent(kAfterJournalLba, 0));
    assert(!validV2Extent(kAfterJournalLba, UINT32_MAX));
    assert(!validV2Extent(kAfterV1Lba - kSectorsPerCluster, kPagesPerCluster));
    assert(!validV2Extent(kAfterV1Lba + 1, kPagesPerCluster));
    assert(!validV2Extent(kJournalLba, kPagesPerCluster));
    assert(!validV2Extent(UINT64_MAX, kPagesPerCluster));

    storage.sectors = kMediaSectors;
    firstSector = kRootBeginLba;
    endSector = kRootEndLba;
    logSector = kLogLba;
    logBlocks = kLogBlocks;
    bool active;
    uint32_t pages;
    const auto reject = [&](unsigned expectedReads) {
        anchorReads = 0;
        assert(!yogaStoreOpen(active, pages) && !active && pages == 0);
        assert(!busy && !storeSector && anchorReads == expectedReads);
    };
    v1Arg = "262144";
    v2Arg = "166067";
    reject(0); // Two store selectors.
    v1Arg = nullptr;
    const char *bad[] = {"", "zero", "-1", "166067x", "4294967296", "262144", "166066", "000000166067"};
    for (auto value : bad) { v2Arg = value; reject(0); }
    v2Arg = "166067";
    corruptLba = kStoreV1Lba;
    reject(1);
    corruptLba = kAfterV1Lba - kSectorsPerPage;
    reject(2);
    const unsigned fields[] = {0, 8, 24, 28, sizeof(StoreAnchor), kPageBytes - 1};
    for (unsigned offset : fields) {
        corruptByte = offset;
        corruptLba = testStoreLba;
        reject(3);
        corruptLba = testStoreLba + (testStorePages - 1) * kSectorsPerPage;
        reject(4);
    }
    corruptLba = anchorReads = 0;
    assert(yogaStoreOpen(active, pages) && active && pages == testStorePages && anchorReads == 4);
    assert(storeSector == testStoreLba && storeBlocks == pages);
    assert(!yogaStoreIO(true, 0, media, 1) && !yogaStoreIO(true, pages-1, media, 1));
    assert(!yogaStoreIO(true, pages-2, media, 2) && !yogaStoreIO(true, UINT32_MAX, media, 1));
    assert(yogaStoreIO(true, pages-2, media, 1));
    assert(!yogaJournalIO(true, 1, media, 1));
    setupDataState = 0;
    dellDataStatus(4, 2);
    assert(yoga_data_finished(true));
    v1Arg = "262144";
    v2Arg = nullptr;
    anchorReads = 0;
    assert(yogaStoreOpen(active, pages) && active && pages == 0 && anchorReads == 2);
    assert(storeSector == kStoreV1Lba && storeBlocks == kStoreV1Blocks);
}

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
        if (sampled == 46) {
            assert(collecting && maps == 4 && reads == 46 * 33);
            // Simulate timer-hook counters during one slow sampler interval.
            samples[1][2].update(0,0,0);
            samples[1][2].update(20000000,27000000000ULL,192000000);
        }
        if (sampled == 61) throw Finished{};
        return;
    }
    assert(ms == 2000 && !busy);
    if (ticks == 90) {
        // An unsupported request after the initial boot burst must still
        // be reported. Repeated requests are counted without extra rows.
        const YogaKeyTrace::Event fv = {136, 78, 1, 1, 0xe00002c7};
        assert(yogaKeyTrace.observe(YogaKeyTrace::Unsupported, fv));
        assert(!yogaKeyTrace.observe(YogaKeyTrace::Unsupported, fv));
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
    yogaKeyTrace.opened();
    assert(!yogaKeyTrace.observe(YogaKeyTrace::Success, {11, 0, 0, 0, 0}));
    assert(!yogaKeyTrace.observe(YogaKeyTrace::MissingUserBag, {186, 17, 1, 0, 0xe00002f0}));
    yoga_bootlog_putc('x');
    try { worker(nullptr, 0); } catch (Finished &) {}
    assert(yogaWriterProgress() == (240ull << 8));
    assert(ticks == 241 && sampled == 0 && reads == 0);
    assert(yogaCriticalPending());
    yoga_critical_stage(0,0);
    assert(!yogaCriticalPending());
    try { sampler(nullptr, 0); } catch (Finished &) {}
    assert(ticks == 241 && collecting && maps == 4 && reads == 61 * 33);
    assert(total < sizeof(earlyCapture));
    const auto *capture=reinterpret_cast<const char *>(earlyCapture);
    assert(strstr(capture,"Thena amu cluster=1 report=47 cores=1 n=1 core_us=20000000 cycles=27000000000 ref=192000000 flat_us=0 gaps=0 deferred=0 duty_pct=50 active_MHz=2700 effective_MHz=1350 overflow=0\n"));
    assert(strstr(capture,"Thena amu cluster=1 report=48 cores=0 n=0 core_us=0 "));
    assert(strstr(capture,"Thena amu cluster=2 report=61 cores=0 n=0 core_us=0 "));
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
    testStoreTransport();
}
