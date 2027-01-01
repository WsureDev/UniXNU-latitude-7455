// SPDX-License-Identifier: MIT
#include "YogaUsbTransport.h"
#include "usb_msc.h"
#include "YogaReadCache.h"
#include "YogaDataGate.h"
#include "DellStoreLayout.h"

#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <kern/task.h>
#include <pexpert/pexpert.h>

extern "C" void yoga_bootlog_start(void);
extern "C" unsigned dell_root_interval_us(void);
extern "C" void dell_bootlog_row(const char *,unsigned);
extern "C" void dell_root_status(unsigned saved);
extern "C" void yoga_display_report(void) __attribute__((weak));
extern "C" void yoga_gpu_power_report(void);
extern "C" bool yoga_gpu_cx_probe(void);

namespace {
// Latitude 7455 middle left USB-C: QCOM0C8C / URS1 / USB1, direct root port 2.
// Do not reset unrelated controllers while looking for the root device.
constexpr IOPhysicalAddress kMiddleXhciBase = 0x0a800000;
constexpr IOByteCount kMiddleXhciBytes = 0x8000;
constexpr IOByteCount kArenaBytes = 1024 * 1024;
constexpr uint32_t kSectorsPerBlock = 4096 / YOGA_USB_SECTOR_BYTES;

yoga_usb_msc storage;
IOBufferMemoryDescriptor *arena;
IOMemoryMap *registers;
IOLock *ioLock;
uint64_t firstSector;
uint64_t endSector;
bool storageReady;
bool busy;
uint64_t logSector;
uint32_t logBlocks;
YogaReadCache readCache;
static_assert(YOGA_USB_READ_BYTES == 16 * 4096, "cache transport chunk");
uint64_t readCount, readBytes, readTime, readWait, readErrors;

bool claimBus()
{
    return !__atomic_exchange_n(&busy, true, __ATOMIC_ACQUIRE);
}

// Normal I/O holds ioLock. Only the nonblocking panic snapshot can still
// own the DMA buffer, and that path never waits for ioLock.
bool claimNormalBus()
{
    for (unsigned ms = 0; ms < 1500; ++ms) {
        if (claimBus()) return true;
        IOSleep(1);
    }
    return claimBus();
}

void releaseBus()
{
    __atomic_store_n(&busy, false, __ATOMIC_RELEASE);
}
}

extern "C" uint32_t xhci_rd32(uintptr_t address)
{
    return *reinterpret_cast<volatile uint32_t *>(address);
}

extern "C" void xhci_wr32(uintptr_t address, uint32_t value)
{
    *reinterpret_cast<volatile uint32_t *>(address) = value;
}

extern "C" uint64_t xhci_rd64(uintptr_t address)
{
    return *reinterpret_cast<volatile uint64_t *>(address);
}

extern "C" void xhci_wr64(uintptr_t address, uint64_t value)
{
    *reinterpret_cast<volatile uint64_t *>(address) = value;
}

extern "C" void xhci_delay_us(uint64_t us)
{
    if (us >= 1000) {
        IOSleep(static_cast<unsigned>(us / 1000));
        us %= 1000;
    }
    if (us) IODelay(static_cast<unsigned>(us));
}

extern "C" uint64_t xhci_now_us(void)
{
    uint64_t ticks;
    asm volatile("mrs %0, cntvct_el0" : "=r"(ticks));
    // Hamoa's 19.2 MHz architectural counter, independent of the CPU clock.
    return (ticks / 96) * 5 + (ticks % 96) * 5 / 96;
}

static void dellBoxReport()
{
    const auto &s = storage.controller.stats;
    printf("Dell BOX: init=%u step=%u port=%u speed=%u id=%04x:%04x sectors=%u\n",
           s.init_step, storage.step, storage.device.port, storage.device.speed, storage.vid,
           storage.pid, storage.sectors);
    printf("Dell PORTSC: before=%08x/%08x/%08x/%08x after=%08x/%08x/%08x/%08x resets=%u\n",
           s.before[0], s.before[1], s.before[2], s.before[3],
           s.after[0], s.after[1], s.after[2], s.after[3], s.reset_mask);
    printf("Dell ENUM: connect=%08x tries=%u addrCC=%u/%u/%u\n",
           s.ss_connect, s.ss_attempts, s.ss_address[0], s.ss_address[1], s.ss_address[2]);
    printf("Dell RESET: hot=%08x/%08x warm=%08x/%08x hot=%08x/%08x\n",
           s.ss_reset[0], s.ss_status[0], s.ss_reset[1], s.ss_status[1], s.ss_reset[2], s.ss_status[2]);
    printf("Dell BOT: cmd=%u cc=%u fail=%u event=%u sense=%02x/%02x/%02x\n",
           s.last_cmd, s.last_code, s.failed_code, s.last_completion,
           storage.sense_key, storage.asc, storage.ascq);
}

static bool checkDellRoot()
{
    // Verify the physical extent before publishing this storage or opening the log.
    // Only the three-window 26C5035r SHNGROOT v1 image is supported here.
    static const uint8_t header[] = {
        'S', 'H', 'N', 'G', 'R', 'O', 'O', 'T', 1, 0, 0, 0, 3, 0, 0, 0,
        0, 0, 0x10, 0x11, 4, 0, 0, 0
    };
    storage.step = 7;
    if (yoga_usb_msc_read(&storage, static_cast<uint32_t>(firstSector), kSectorsPerBlock)) return false;
    const volatile uint8_t *p = storage.buffer;
    storage.step = 8;
    for (unsigned i = 0; i < sizeof(header); ++i) {
        if (p[i] != header[i]) return false;
    }
    return true;
}

extern "C" void dell_bench_verify(void);
bool yogaUsbStart(const char **reason)
{
    if (storageReady) return true;
    uint64_t sectors = 0;
    if (!PE_parse_boot_argn("yoga-usb-root-lba", &firstSector, sizeof(firstSector)) ||
        !PE_parse_boot_argn("yoga-usb-root-sectors", &sectors, sizeof(sectors)) ||
        !firstSector || !sectors || (firstSector | sectors) % kSectorsPerBlock ||
        firstSector > UINT32_MAX || sectors > UINT32_MAX - firstSector) {
        *reason = "Yoga USB root extent missing or unaligned";
        return false;
    }
    if (sectors != 34113536 || firstSector < 4194304) {
        *reason = "Dell BOX unexpected root extent";
        return false;
    }
    endSector = firstSector + sectors;
    printf("Dell USB-C: xHCI base=0x%08x\n", static_cast<unsigned>(kMiddleXhciBase));
    IODeviceMemory *mmio = IODeviceMemory::withRange(kMiddleXhciBase, kMiddleXhciBytes);
    if (mmio) {
        registers = mmio->map(kIOMapAnywhere | kIOMapInhibitCache);
        mmio->release();
    }
    if (!registers) {
        *reason = "Dell USB-C xHCI MMIO map failed";
        return false;
    }

    // The inherited path assumes the DMA domain remains usable after EBS.
    // Keep one coherent physical arena pinned for the lifetime of the driver.
    arena = IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous) |
        static_cast<IOOptionBits>(kIOMapInhibitCache) | static_cast<IOOptionBits>(kIOMemoryMapperNone),
        kArenaBytes, YOGA_USB_READ_BYTES);
    if (!arena || arena->prepare() != kIOReturnSuccess) {
        *reason = "Dell USB-C xHCI DMA allocation failed";
        return false;
    }
    IOByteCount contiguous = 0;
    const uint64_t bus = arena->getPhysicalSegment(0, &contiguous, kIOMemoryMapperNone);
    ioLock = IOLockAlloc();
    if (!bus || bus % YOGA_USB_READ_BYTES || contiguous < kArenaBytes || !ioLock) {
        *reason = "Dell USB-C xHCI DMA arena is not contiguous and aligned";
        return false;
    }
    auto *memory = static_cast<uint8_t *>(arena->getBytesNoCopy());
    if (yoga_usb_msc_start(&storage, registers->getVirtualAddress(), memory, bus, kArenaBytes)) {
        printf("Yoga USB: xHCI init step %u, storage step %u\n", storage.controller.stats.init_step, storage.step);
        dellBoxReport();
        if (storage.step == 6) {
            *reason = "Dell BOX expected USB bridge 152d:0583";
            return false;
        }
        // msc_start clears device first. address_device records a nonzero
        // port before the first command, including when that command fails.
        if (storage.step == 2) {
            *reason = storage.device.port ? "Dell USB-C xHCI device addressing failed"
                                          : "Dell USB-C no ready root port";
            if (!storage.device.port && storage.controller.stats.ss_connect)
                *reason = "Dell USB-C port reset or link failed";
        } else {
            *reason = "Dell USB-C xHCI or USB mass storage initialization failed";
        }
        return false;
    }
    if (endSector > storage.sectors) {
        *reason = "Yoga USB root extent exceeds the attached disk";
        return false;
    }
    const bool verified = checkDellRoot();
    dellBoxReport();
    if (!verified) {
        *reason = storage.step == 7 ? "Dell BOX root read failed" : "Dell SHNGROOT header missing";
        return false;
    }
    printf("Dell BOX: SHNGROOT OK, direct USB-C\n");
    readCache.data = static_cast<uint8_t *>(IOMalloc(4096 * YogaReadCache::slots));
    printf("Yoga USB: port speed ID=%u cache KiB=%u burst_out=%u burst_in=%u\n", storage.device.speed,
           readCache.data ? 4u * YogaReadCache::slots : 0u, storage.burst[0], storage.burst[1]);
    storageReady = true;
    printf("Dell USB-C: xHCI ready, port=%u, %u sectors, root [%llu, %llu)\n",
           storage.device.port, storage.sectors, (unsigned long long)firstSector, (unsigned long long)endSector);
    yoga_bootlog_start();
    dell_bench_verify();
    return true;
}

bool yogaUsbRootRange(uint64_t *first, uint64_t *last, const char **reason)
{
    if (!storageReady) {
        *reason = "Yoga USB root extent is unavailable";
        return false;
    }
    *first = firstSector / kSectorsPerBlock;
    *last = endSector / kSectorsPerBlock - 1;
    return true;
}

IOReturn yogaUsbRead4k(uint8_t lun, uint64_t lba, uint32_t blocks, void *buffer)
{
    const uint64_t sector = lba * kSectorsPerBlock;
    const uint64_t count = static_cast<uint64_t>(blocks) * kSectorsPerBlock;
    if (!storageReady || lun || !blocks || !buffer || lba > UINT32_MAX / kSectorsPerBlock ||
        sector < firstSector || sector >= endSector || count > endSector - sector) {
        return kIOReturnBadArgument;
    }
    const uint64_t entered = xhci_now_us();
    IOLockLock(ioLock);
    const uint64_t acquired = xhci_now_us();
    if (!claimNormalBus()) {
        IOLockUnlock(ioLock);
        return kIOReturnBusy;
    }
    auto fetch = [](uint64_t at, uint32_t n) {
        return yoga_usb_msc_root_read(&storage, static_cast<uint32_t>(at * kSectorsPerBlock),
                                      n * kSectorsPerBlock, dell_root_interval_us()) == 0;
    };
    const uint32_t done = readCache.read(lba, blocks, endSector / kSectorsPerBlock,
                                         static_cast<uint8_t *>(buffer), storage.buffer, fetch);
    const IOReturn result = done == blocks ? kIOReturnSuccess : kIOReturnIOError;
    __atomic_fetch_add(&readCount, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&readBytes, done * 4096ULL, __ATOMIC_RELAXED);
    __atomic_fetch_add(&readWait, acquired - entered, __ATOMIC_RELAXED);
    __atomic_fetch_add(&readTime, xhci_now_us() - acquired, __ATOMIC_RELAXED);
    if (result) __atomic_fetch_add(&readErrors, 1, __ATOMIC_RELAXED);
    releaseBus();
    IOLockUnlock(ioLock);
    return result;
}

// Storage updates are serialized by the RAM block gate. The log worker
// takes an atomic summary. It never locks or reads the Data volume.
// Bits 0..27 are the first free block/slot. Bits 28..55 are the first free
// block/slot at open. Bits 56..63: 0 unexamined, 1 volatile, 2 journal, 3 failed, 4 store.
namespace { uint64_t setupDataState; YogaDataGate dataGate; }
extern "C" bool yoga_data_finished(bool started);
extern "C" bool yoga_data_finished(bool started)
{
    char lba[32]={}, id[64]={}, store[32]={};
    const bool address=PE_parse_boot_arg_str("yoga-data-lba",lba,sizeof lba);
    const bool key=PE_parse_boot_arg_str("yoga-data-id",id,sizeof id);
    const bool directStore=PE_parse_boot_arg_str("ydc",store,sizeof store) ||
                           PE_parse_boot_arg_str("yd2",store,sizeof store);
    const unsigned seen=unsigned(__atomic_load_n(&setupDataState,__ATOMIC_ACQUIRE)>>56);
    return YogaDataGate::ready(dataGate.finish(started,address,key,seen,directStore));
}

bool yogaAllowPublish()
{
    const uint64_t first=xhci_now_us();
    YogaDataGate::State state;
    // Existing sleep cadence only yields the CPU while the producer works.
    constexpr unsigned dataPollIntervalMs = 10;
    while ((state=dataGate.poll())==YogaDataGate::WAITING) IOSleep(dataPollIntervalMs);
    const bool ok=YogaDataGate::ready(state);
    printf("NativeUfs: data_state=%s waited_ms=%llu publish=%u\n",YogaDataGate::name(state),
           (unsigned long long)((xhci_now_us()-first)/1000),unsigned(ok));
    return ok;
}

void dellEcRootsReady();
void yogaRootsPublished() { dataGate.published(); dellEcRootsReady(); }
bool yogaRootsReady() { return dataGate.complete(); }

void dellDataStatus(unsigned mode,unsigned cursor);
void dellDataStatus(unsigned mode,unsigned cursor)
{
    const uint64_t old=__atomic_load_n(&setupDataState,__ATOMIC_RELAXED);
    if((old>>56)==3)return;
    const uint64_t capped=cursor & 0xfffffffULL;
    const uint64_t prior=(old>>28)&0xfffffffULL;
    const uint64_t initial=prior ? prior : capped;
    const uint64_t summary=(uint64_t(mode)<<56)|(initial<<28)|capped;
    __atomic_store_n(&setupDataState,summary,__ATOMIC_RELEASE);
}

// Count requested pauses, not time asleep or measured power savings.
extern "C" void dell_root_status(unsigned saved)
{
    unsigned long long count[4];
    for (unsigned i = 0; i < 4; ++i)
        count[i] = __atomic_load_n(&storage.root_intervals[i], __ATOMIC_RELAXED);
    char text[176];
    const int n = snprintf(text, sizeof text,
        "\nThena pace us125=%llu us250=%llu us500=%llu us1000=%llu extra=%u\n",
        count[0], count[1], count[2], count[3], saved);
    if (n > 0 && n < int(sizeof text)) dell_bootlog_row(text, unsigned(n));
    const uint64_t st=__atomic_load_n(&setupDataState,__ATOMIC_ACQUIRE);
    const int dataN=snprintf(text,sizeof text,"\nThena data mode=%u opened=%u next=%u\n",
                             unsigned(st>>56),unsigned((st>>28)&0xfffffffu),unsigned(st&0xfffffffu));
    if (dataN>0 && dataN<int(sizeof text)) dell_bootlog_row(text,unsigned(dataN));
}

bool yogaUsbLogOpen(uint64_t lba, uint32_t blocks, const uint8_t identity[16])
{
    const uint64_t sectors = static_cast<uint64_t>(blocks) * kSectorsPerBlock;
    if (!storageReady || !lba || (lba % kSectorsPerBlock) || lba >= storage.sectors ||
        sectors > storage.sectors - lba || (lba < endSector && firstSector < lba + sectors)) return false;
    if (yoga_usb_msc_read(&storage, static_cast<uint32_t>(lba), kSectorsPerBlock)) return false;

    uint8_t header[28];
    const volatile uint8_t *dma = storage.buffer;
    for (unsigned i = 0; i < sizeof(header); ++i) header[i] = dma[i];
    if (memcmp(header, "YOGALOG1", 8) || memcmp(header + 8, identity, 16)) return false;
    uint32_t declaredBlocks;
    memcpy(&declaredBlocks, header + 24, sizeof(declaredBlocks));
    if (declaredBlocks != blocks) return false;
    logSector = lba;
    logBlocks = blocks;
    return true;
}

bool yogaUsbLogLock(bool panic, bool queue)
{
    if (!logBlocks) return false;
    if (panic) {
        // The owner may already be stopped. Never sleep, steal its DMA
        // buffer or wait indefinitely for a transfer to complete.
        for (unsigned i = 0; i < 100; ++i) {
            if (claimBus()) return true;
            IODelay(50);
        }
        return claimBus();
    }
    // Only the dedicated snapshot thread may queue behind normal I/O.
    // The critical-exit hook has its own bounded try-lock budget.
    if (queue) IOLockLock(ioLock);
    else if (!IOLockTryLock(ioLock)) return false;
    if (claimBus()) return true;
    IOLockUnlock(ioLock);
    return false;
}

void yogaUsbLogUnlock(bool panic)
{
    releaseBus();
    if (!panic) IOLockUnlock(ioLock);
}

bool yogaUsbLogRead(uint32_t block, uint8_t *bytes, uint32_t count)
{
    if (!count || block >= logBlocks || count > logBlocks - block || count > YOGA_USB_READ_BYTES / 4096 ||
        yoga_usb_msc_read(&storage, static_cast<uint32_t>(logSector + block * kSectorsPerBlock),
                          count * kSectorsPerBlock)) return false;
    memcpy(bytes, storage.buffer, count * 4096);
    return true;
}

bool yogaUsbLogWrite(uint32_t block, const uint8_t *bytes, uint32_t count)
{
    if (!block || !count || block >= logBlocks || count > logBlocks - block ||
        count > YOGA_USB_READ_BYTES / 4096) return false;
    memcpy(storage.buffer, bytes, count * 4096);
    return yoga_usb_msc_write(&storage, static_cast<uint32_t>(logSector + block * kSectorsPerBlock),
                              count * kSectorsPerBlock) == 0;
}

bool yogaUsbLogSync()
{
    return yoga_usb_msc_sync(&storage) == 0;
}

namespace {
uint64_t journalSector;
uint64_t storeSector;
uint32_t storeBlocks;
namespace Layout = DellStoreLayout;
constexpr uint32_t journalBlocks = Layout::kJournalBlocks;
static_assert(kSectorsPerBlock == Layout::kSectorsPerPage, "invalid transport sector size");
// Only this Dell enclosure layout can opt into the existing append-only
// journal and in-place stores. Leave every 128 KiB cluster touched by
// root, ZAP, log or the immutable 4 GiB journal completely alone.
// These are LBAs on the verified 512-byte JMicron USB device, never NVMe.
static bool setupDataSpan(uint64_t lba,uint64_t mediaSectors,uint64_t rootBegin,
                          uint64_t rootEnd,uint64_t logBegin,uint32_t logCount)
{
    constexpr uint64_t span=uint64_t(journalBlocks)*kSectorsPerBlock;
    return mediaSectors==Layout::kMediaSectors && rootBegin==Layout::kRootBeginLba &&
           rootEnd==Layout::kRootEndLba && logBegin==Layout::kLogLba && logCount==Layout::kLogBlocks &&
           lba>=Layout::kAfterLogLba && !(lba%Layout::kSectorsPerCluster) && lba<=Layout::kDataEndLba-span;
}
static bool setupStoreSpan(uint64_t storeLba,uint64_t journalLba,uint64_t mediaSectors,
                           uint64_t rootBegin,uint64_t rootEnd,uint64_t logBegin,uint32_t logCount)
{
    constexpr uint64_t jSpan=uint64_t(journalBlocks)*kSectorsPerBlock;
    constexpr uint64_t sSpan=uint64_t(Layout::kStoreV1Blocks)*kSectorsPerBlock;
    if (!setupDataSpan(journalLba,mediaSectors,rootBegin,rootEnd,logBegin,logCount))
        return false;
    if (storeLba<Layout::kAfterLogLba || (storeLba%Layout::kSectorsPerCluster) ||
        storeLba>Layout::kDataEndLba-sSpan)
        return false;
    return storeLba+sSpan<=journalLba || journalLba+jSpan<=storeLba;
}

// Disk anchors are little-endian on this arm64 target. Read while owning the
// DMA buffer. V1 reserves the last word and V2 binds it to the starting LCN.
struct StoreAnchor {
    char magic[8];
    uint8_t identity[16];
    uint32_t pages;
    uint32_t cluster;
};
static_assert(sizeof(StoreAnchor) == 32, "YOGADST anchor layout");

static bool readStoreAnchor(uint64_t lba, const char *id, bool v2, uint32_t cluster, uint32_t &pages)
{
    if (yoga_usb_msc_read(&storage, static_cast<uint32_t>(lba), kSectorsPerBlock)) return false;
    const volatile uint8_t *dma = storage.buffer;
    StoreAnchor header;
    auto *dst = reinterpret_cast<uint8_t *>(&header);
    for (unsigned i = 0; i < sizeof(header); ++i) dst[i] = dma[i];
    if (memcmp(header.magic, v2 ? "YOGADST2" : "YOGADST1", sizeof(header.magic)) ||
        header.cluster != (v2 ? cluster : 0u)) return false;
    for (unsigned i = 0; i < sizeof(header.identity); ++i) {
        const unsigned byte = header.identity[i];
        if (id[2*i] != "0123456789abcdef"[byte >> 4] ||
            id[2*i+1] != "0123456789abcdef"[byte & 15]) return false;
    }
    for (unsigned i = sizeof(header); i < Layout::kPageBytes; ++i)
        if (dma[i]) return false;
    pages = header.pages;
    return true;
}

static bool verifyStorePair(uint64_t lba, const char *id, bool v2, uint32_t cluster, uint32_t &pages)
{
    if (!readStoreAnchor(lba, id, v2, cluster, pages)) return false;
    // Validate the complete extent before using an on-disk length to seek.
    if (v2 ? !Layout::validV2Extent(lba, pages) : pages != Layout::kStoreV1Blocks) return false;
    uint32_t tailPages = 0;
    return readStoreAnchor(lba + uint64_t(pages - 1) * kSectorsPerBlock,
                           id, v2, cluster, tailPages) && tailPages == pages;
}
}

bool yogaJournalOpen(bool &enabled)
{
    uint64_t lba = 0;
    char id[34] = {};
    enabled = false;
    const bool arg = PE_parse_boot_argn("yoga-data-lba", &lba, sizeof(lba));
    const bool key = PE_parse_boot_arg_str("yoga-data-id", id, sizeof(id));
    if (!arg && !key) return true;
    constexpr uint64_t sectors = journalBlocks * kSectorsPerBlock;
    if (!storageReady || !logBlocks || !arg || !key || !lba || lba % kSectorsPerBlock ||
        !setupDataSpan(lba,storage.sectors,firstSector,endSector,logSector,logBlocks) ||
        id[32] || lba > UINT32_MAX - (sectors - 1) || lba >= storage.sectors || sectors > storage.sectors - lba ||
        (lba < endSector && firstSector < lba + sectors) ||
        (lba < logSector + logBlocks * kSectorsPerBlock && logSector < lba + sectors)) return false;

    IOLockLock(ioLock);
    if (!claimNormalBus()) { IOLockUnlock(ioLock); return false; }
    bool ok = true;
    for (unsigned i = 0; i < 2 && ok; ++i) {
        const auto at = static_cast<uint32_t>(lba + i * (sectors - kSectorsPerBlock));
        if (yoga_usb_msc_read(&storage, at, kSectorsPerBlock)) { ok = false; break; }
        uint8_t header[28];
        const volatile uint8_t *dma = storage.buffer;
        for (unsigned j = 0; j < sizeof(header); ++j) header[j] = dma[j];
        uint32_t count;
        memcpy(&count, header + 24, sizeof(count));
        ok = !memcmp(header, "YOGADAT1", 8) && count == journalBlocks;
        for (unsigned j = 0; j < 32 && ok; ++j) {
            unsigned nibble = (header[8 + j / 2] >> ((1 - j % 2) * 4)) & 15;
            ok = id[j] == "0123456789abcdef"[nibble];
        }
    }
    if (ok) { journalSector = lba; enabled = true; }
    releaseBus();
    IOLockUnlock(ioLock);
    return ok;
}

bool yogaJournalIO(bool write, uint32_t block, uint8_t *data, uint32_t count)
{
    // With either store active, the existing journal is strictly read-only.
    if (write && storeSector) return false;
    if (!journalSector || !block || !count || !data || block >= journalBlocks - 1 ||
        count > journalBlocks - 1 - block || count > YOGA_USB_READ_BYTES / 4096) return false;
    IOLockLock(ioLock);
    if (!claimNormalBus()) { IOLockUnlock(ioLock); return false; }
    const auto lba = static_cast<uint32_t>(journalSector + block * kSectorsPerBlock);
    bool ok;
    if (write) {
        memcpy(storage.buffer, data, count * 4096);
        const auto start = xhci_now_us();
        const int rc = yoga_usb_msc_write(&storage, lba, count * kSectorsPerBlock);
        const int sync = rc ? 0 : yoga_usb_msc_sync(&storage);
        ok = !rc && !sync;
        const auto elapsed = xhci_now_us() - start;
        if (!ok || elapsed > 1000000)
            printf("Yoga journal: page=%u n=%u write=%d sync=%d us=%llu\n",
                   block, count, rc, sync, (unsigned long long)elapsed);
    } else {
        ok = !yoga_usb_msc_read(&storage, lba, count * kSectorsPerBlock);
        if (ok) memcpy(data, storage.buffer, count * 4096);
    }
    releaseBus();
    IOLockUnlock(ioLock);
    return ok;
}

bool yogaStoreOpen(bool &enabled, uint32_t &seededPages)
{
    enabled = false;
    seededPages = 0;
    char legacy[Layout::kClusterArgBytes] = {}, seeded[Layout::kClusterArgBytes] = {};
    const bool v1 = PE_parse_boot_arg_str("ydc", legacy, sizeof(legacy));
    const bool v2 = PE_parse_boot_arg_str("yd2", seeded, sizeof(seeded));
    if (!v1 && !v2) return true;
    if (v1 && v2) return false;
    // Read the menu's canonical decimal LCN without truncating to a smaller
    // type or allowing an invalid store argument to fall back to the journal.
    const char *value = v2 ? seeded : legacy;
    if (!value[0] || value[0] == '0' || value[Layout::kClusterArgBytes - 2]) return false;
    uint32_t cluster = 0;
    for (const char *p = value; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        const unsigned digit = *p - '0';
        if (cluster > (UINT32_MAX - digit) / 10u) return false;
        cluster = cluster * 10u + digit;
    }
    uint64_t journalLba = 0;
    char id[34] = {};
    const bool hasLba = PE_parse_boot_argn("yoga-data-lba", &journalLba, sizeof(journalLba));
    const bool hasKey = PE_parse_boot_arg_str("yoga-data-id", id, sizeof(id));
    const uint64_t lba = Layout::kHeapLba + uint64_t(cluster) * Layout::kSectorsPerCluster;
    // Preflight the original extent, identity, and the first V2 cluster
    // before reading any anchors. V1 retains its existing flexible LCN.
    if (!storageReady || !hasLba || !hasKey || id[32] ||
        !setupStoreSpan(v2 ? Layout::kStoreV1Lba : lba, journalLba, storage.sectors,
                        firstSector, endSector, logSector, logBlocks) ||
        (v2 && (journalLba != Layout::kJournalLba ||
                !Layout::validV2Extent(lba, Layout::kPagesPerCluster)))) return false;

    IOLockLock(ioLock);
    if (!claimNormalBus()) { IOLockUnlock(ioLock); return false; }
    uint32_t pages = 0;
    const bool ok = (!v2 || verifyStorePair(Layout::kStoreV1Lba, id, false, 0, pages)) &&
                    verifyStorePair(lba, id, v2, cluster, pages);
    if (ok) {
        storeSector = lba;
        storeBlocks = pages;
        enabled = true;
        if (v2) seededPages = pages;
    }
    releaseBus();
    IOLockUnlock(ioLock);
    printf("Yoga Store: v%u cluster=%u pages=%u anchors=%s\n",
           v2 ? 2u : 1u, cluster, pages, ok ? "ok" : "rejected");
    return ok;
}

bool yogaStoreIO(bool write, uint32_t block, uint8_t *data, uint32_t count)
{
    if (!storeSector || !block || !count || !data || block >= storeBlocks - 1 ||
        count > storeBlocks - 1 - block || count > YOGA_USB_READ_BYTES / 4096) return false;
    IOLockLock(ioLock);
    if (!claimNormalBus()) { IOLockUnlock(ioLock); return false; }
    const auto lba = static_cast<uint32_t>(storeSector + uint64_t(block) * kSectorsPerBlock);
    bool ok;
    if (write) {
        memcpy(storage.buffer, data, count * 4096);
        const auto start = xhci_now_us();
        const int rc = yoga_usb_msc_write(&storage, lba, count * kSectorsPerBlock);
        ok = !rc;
        const auto elapsed = xhci_now_us() - start;
        if (!ok || elapsed > 1000000)
            printf("Yoga store: block=%u n=%u write=%d us=%llu\n",
                   block, count, rc, (unsigned long long)elapsed);
    } else {
        ok = !yoga_usb_msc_read(&storage, lba, count * kSectorsPerBlock);
        if (ok) memcpy(data, storage.buffer, count * 4096);
    }
    releaseBus();
    IOLockUnlock(ioLock);
    return ok;
}

bool yogaStoreSync()
{
    if (!storeSector) return false;
    IOLockLock(ioLock);
    if (!claimNormalBus()) { IOLockUnlock(ioLock); return false; }
    const auto start = xhci_now_us();
    const int rc = yoga_usb_msc_sync(&storage);
    const auto elapsed = xhci_now_us() - start;
    if (rc || elapsed > 1000000)
        printf("Yoga store: sync=%d us=%llu\n", rc, (unsigned long long)elapsed);
    releaseBus();
    IOLockUnlock(ioLock);
    return !rc;
}

extern "C" bool yoga_usb_read_zap(uint8_t *buf, uint32_t maxBytes, uint32_t *outBytes)
{
    if (outBytes) *outBytes = 0;
    if (!buf || maxBytes < 52u) return false;
    uint64_t lba = 0;
    uint32_t bytes = 0;
    const bool hasLba = PE_parse_boot_argn("yoga-zap-lba", &lba, sizeof(lba));
    const bool hasLen = PE_parse_boot_argn("yoga-zap-bytes", &bytes, sizeof(bytes));
    if (!hasLba || !hasLen || !storageReady || !lba || (lba % kSectorsPerBlock) != 0 ||
        bytes < 52u || bytes > maxBytes || bytes > 16384u) return false;
    const uint32_t sectors = ((bytes + 4095u) & ~4095u) / 512u;
    if (!sectors || sectors > YOGA_USB_READ_BYTES / 512u || lba > UINT32_MAX - (sectors - 1u) ||
        lba >= storage.sectors || sectors > storage.sectors - lba ||
        (lba < endSector && firstSector < lba + sectors) ||
        (logBlocks && lba < logSector + logBlocks * kSectorsPerBlock && logSector < lba + sectors) ||
        (journalSector && lba < journalSector + journalBlocks * kSectorsPerBlock && journalSector < lba + sectors) ||
        (storeSector && lba < storeSector + uint64_t(storeBlocks) * kSectorsPerBlock && storeSector < lba + sectors)) {
        return false;
    }
    IOLockLock(ioLock);
    if (!claimNormalBus()) { IOLockUnlock(ioLock); return false; }
    const bool ok = (yoga_usb_msc_read(&storage, static_cast<uint32_t>(lba), static_cast<uint16_t>(sectors)) == 0);
    if (ok) {
        memcpy(buf, storage.buffer, bytes);
        if (outBytes) *outBytes = bytes;
    }
    releaseBus();
    IOLockUnlock(ioLock);
    return ok;
}

#include "YogaTelemetry.h"
#include "YogaAdreno.h"
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSData.h>

static void yogaProbeGraphics()
{
    auto *node = IORegistryEntry::fromPath("/chosen/yoga-gpu", gIODTPlane);
    if (!node) {
        printf("Yoga GPU: ADT resources absent\n");
        return;
    }
    const char *invalid = YogaAdreno::probe([&](const char *key, uint32_t &value) {
        auto *property = OSDynamicCast(OSData, node->getProperty(key));
        if (!property || property->getLength() != sizeof(value)) return false;
        memcpy(&value, property->getBytesNoCopy(), sizeof(value));
        return true;
    });
    node->release();
    if (invalid) printf("Yoga GPU: incompatible resource %s\n", invalid);
    else printf("Yoga GPU: X1-85 43050c01 ADT matched, GMU/SMMU not started\n");
}

static int yogaServiceCount(const char *name)
{
    OSDictionary *matching = IOService::serviceMatching(name);
    OSIterator *it = matching ? IOService::getMatchingServices(matching) : nullptr;
    if (matching) matching->release();
    if (!it) return -1;
    unsigned count = 0;
    while (it->getNextObject()) ++count;
    it->release();
    return count;
}

extern "C" {
extern volatile uint64_t ml_cpu_up_processors;
extern volatile uint32_t armcpu_core_timer[12], armcpu_core_sgi[12], armcpu_cpu_init_completed;
extern volatile uint64_t native_data_io_reads, native_data_io_writes, native_ram_block_failures;
}

namespace {
YogaCoreSample samples[3][4];
YogaAmuTotals cpuCursor[3][4]; // Owned solely by the existing sampler thread.
bool collecting;
IOMemoryMap *sensors[3];
IOMemoryMap *channel;

IOMemoryMap *mapStatus(IOPhysicalAddress base)
{
    auto *descriptor = IODeviceMemory::withRange(base, 4096);
    if (!descriptor) return nullptr;
    auto *mapping = descriptor->map(kIOMapAnywhere | kIOMapInhibitCache | kIOMapReadOnly);
    descriptor->release();
    return mapping;
}

uint32_t readStatus(IOMemoryMap *mapping, unsigned offset)
{
    return *reinterpret_cast<const volatile uint32_t *>(mapping->getVirtualAddress() + offset);
}
}

// rtclock_intr runs on the sampled CPU with IRQs masked. Never enable counters
// here. Absent AMU or frozen firmware counters produce no MHz sample.
extern "C" void yoga_clock_sample(void)
{
    if (!__atomic_load_n(&collecting, __ATOMIC_RELAXED)) return;
    uint64_t id, features;
    asm volatile("mrs %0, mpidr_el1" : "=r"(id));
    unsigned cluster = (id >> 16) & 255, core = (id >> 8) & 255;
    if (cluster >= 3 || core >= 4) return;
    auto &sample = samples[cluster][core];
    const uint64_t now = xhci_now_us();
    if (now >= sample.previous && now - sample.previous < YogaCoreSample::readIntervalUs) return;
    asm volatile("mrs %0, id_aa64pfr0_el1" : "=r"(features));
    if (((features >> 44) & 15) == 0) {
        sample.previous = now;
        sample.seeded = false;
        return;
    }
    uint64_t cycles, reference;
    asm volatile("mrs %0, S3_3_C13_C4_0\n\tmrs %1, S3_3_C13_C4_1"
                 : "=r"(cycles), "=r"(reference));
    sample.update(now, cycles, reference);
}

void yogaSampleReport()
{
    static uint64_t reports;
    const uint64_t current = reports + 1;
    yogaSampleProgress(current, 1);
    if (current >= 30) {
        const uint64_t writer = yogaWriterProgress();
        printf("Yoga live: report=%llu writer=%llu stage=%u\n",
               (unsigned long long)current, (unsigned long long)(writer >> 8), (unsigned)(writer & 255));
    }
    if (!reports) {
        yogaProbeGraphics();
        // The sampler runs for the lifetime of the transport. Keep
        // its four read-only maps across the switch to slow sampling.
        // X1E80100 TM0..2, CPU top/bottom channels 1..8 and CPUSS 9..10.
        // Snapintosh run173 LEVEL_GET is a raw level, not a frequency.
        for (unsigned c = 0; c < 3; ++c) sensors[c] = mapStatus(0x0c271000 + 4096 * c);
        channel = mapStatus(0x17430000);
        __atomic_store_n(&collecting, true, __ATOMIC_RELEASE);
    }
    // Start live Adreno X1-85 bring-up once YogaAdrenoPlatform, IOSurfaceRoot
    // and NativeLegacyDisplay have attached (report=2 on empty Data, or the
    // first sampler tick after persistent Data replay completes, well before
    // WindowServer launches).
    static bool gpuProbed;
    if (!gpuProbed && current >= 2 && !yogaCriticalPending()) {
        yogaSampleProgress(current, 21);
        gpuProbed = yoga_gpu_cx_probe();
    }
    yogaSampleProgress(current, 2);
    if ((reports >= 30 || reports % 10 == 0) && yoga_display_report)
        yoga_display_report();
    yogaSampleProgress(current, 3);
    if (reports == 5 || reports == 10 || reports == 20 ||
        (reports >= 30 && (reports == 31 || reports % 5 == 0)))
        yoga_gpu_power_report();
    yogaSampleProgress(current, 4);
    if (reports % 10 == 0 || reports == 45) {
        printf("Yoga services: IOWatchdog=%d IOMobileFramebuffer=%d\n",
               yogaServiceCount("IOWatchdog"), yogaServiceCount("IOMobileFramebuffer"));
        printf("Yoga services: AppleKeyStore=%d IOSurfaceRoot=%d IOFramebuffer=%d IOAccelerator=%d IOAES=%d IOEth=%d\n",
               yogaServiceCount("AppleKeyStore"), yogaServiceCount("IOSurfaceRoot"),
               yogaServiceCount("IOFramebuffer"), yogaServiceCount("IOAccelerator"),
               yogaServiceCount("IOAESAccelerator"), yogaServiceCount("IOEthernetInterface"));
        printf("Yoga panel: manager=%d display=%d watchdog=%d\n",
               yogaServiceCount("AppleDisplayManager"), yogaServiceCount("IODisplay"),
               yogaServiceCount("IOWatchdog"));
        printf("Yoga providers: Adreno=%d IOGPU=%d AppleVirtIOEntropy=%d (-1=no iterator)\n",
               yogaServiceCount("YogaAdrenoPlatform"), yogaServiceCount("IOGPU"),
               yogaServiceCount("AppleVirtIOEntropy"));
    }
    for (unsigned c = 0; c < 3; ++c) {
        yogaSampleProgress(current, 10 + 2 * c);
        int peak = -9999;
        unsigned valid = 0;
        if (sensors[c]) {
            for (unsigned s = 1; s <= 10; ++s) {
                int dc;
                if (!yogaTemperature(readStatus(sensors[c], 0xa0 + 4 * s), dc)) continue;
                ++valid;
                if (dc > peak) peak = dc;
            }
        }
        YogaAmuCluster cluster;
        for (unsigned i=0; i<4; ++i) cluster.collect(samples[c][i],cpuCursor[c][i]);
        const auto duty=cluster.dutyPct();
        const auto active=cluster.activeMHz();
        const auto effective=cluster.effectiveMHz();
        const unsigned level = channel ? readStatus(channel, 0x118 + c * 8) : UINT32_MAX;
        yogaSampleProgress(current, 11 + 2 * c);
        // Reserve one numeric row in the existing log buffer even after GOP
        // handoff silences printf. No registry or device I/O on this path.
        // Budget a full 20 decimal digits for every integer in the row.
        const auto &s=cluster.sum;
        char row[sizeof("\nThena amu cluster= report= cores= n= core_us= cycles= ref= flat_us= gaps= deferred= duty_pct= active_MHz= effective_MHz= overflow=\n")
                 + 14*20];
        const int n=snprintf(row,sizeof row,
            "\nThena amu cluster=%u report=%llu cores=%u n=%llu core_us=%llu cycles=%llu ref=%llu flat_us=%llu gaps=%llu deferred=%u duty_pct=%llu active_MHz=%llu effective_MHz=%llu overflow=%u\n",
            c,(unsigned long long)current,cluster.cores,(unsigned long long)s.intervals,
            (unsigned long long)s.coreUs,(unsigned long long)s.cycles,(unsigned long long)s.reference,
            (unsigned long long)s.flatUs,(unsigned long long)s.gaps,cluster.deferred,
            (unsigned long long)duty,(unsigned long long)active,(unsigned long long)effective,unsigned(cluster.overflow));
        if (n>0 && n<int(sizeof row)) dell_bootlog_row(row,unsigned(n));
        printf("Yoga CPU%u: level=%u max_active_MHz=%llu samples=%u peak_dC=%d sensors=%u duty_pct=%llu\n",
               c,level,(unsigned long long)cluster.maxActiveMHz,cluster.cores,peak,valid,(unsigned long long)duty);
    }
#define YOGA_COUNT(x) static_cast<unsigned long long>(__atomic_load_n(&(x), __ATOMIC_RELAXED))
    yogaSampleProgress(current, 20);
    unsigned timer = 0, ipi = 0;
    for (unsigned i = 0; i < 12; ++i) {
        if (armcpu_core_timer[i]) timer |= 1u << i;
        if (armcpu_core_sgi[i]) ipi |= 1u << i;
    }
    printf("Yoga SMP: up=0x%llx timer=0x%x ipi=0x%x sched=%u\n",
           YOGA_COUNT(ml_cpu_up_processors), timer, ipi, armcpu_cpu_init_completed);
    printf("Yoga IO: root_reads=%llu bytes=%llu read_us=%llu wait_us=%llu errors=%llu data_reads=%llu writes=%llu failures=%llu\n",
           YOGA_COUNT(readCount), YOGA_COUNT(readBytes), YOGA_COUNT(readTime), YOGA_COUNT(readWait),
           YOGA_COUNT(readErrors), YOGA_COUNT(native_data_io_reads), YOGA_COUNT(native_data_io_writes),
           YOGA_COUNT(native_ram_block_failures));
    printf("Yoga BOT: reads=%llu blocks=%llu ahead=%llu hits=%llu single=%llu full=%llu\n",
           YOGA_COUNT(readCache.commands), YOGA_COUNT(readCache.fetched),
           YOGA_COUNT(readCache.speculative), YOGA_COUNT(readCache.hits),
           YOGA_COUNT(readCache.singles), YOGA_COUNT(readCache.full));
    printf("Yoga READ10: cbw_us=%llu payload_us=%llu csw_us=%llu\n",
           YOGA_COUNT(storage.read_commands), YOGA_COUNT(storage.read_payload), YOGA_COUNT(storage.read_status));
#undef YOGA_COUNT
    ++reports;
    if (reports == 46 || reports % 10 == 0)
        printf("Yoga sampler: report=%llu complete\n", (unsigned long long)reports);
    yogaSampleProgress(current, 0);
}
