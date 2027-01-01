// SPDX-License-Identifier: MIT
#include <cassert>
#include <initializer_list>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
static bool denyCache;
static int budget = 100, allocated;
static void *IOMallocZero(size_t n) {
    if (!budget || (denyCache && n==65536)) return nullptr;
    --budget; ++allocated;
    return calloc(1, n);
}
static void IOFree(void *p, size_t) { --allocated; free(p); }
#include "YogaDataOverlay.h"
#include "YogaTelemetry.h"
#include "YogaAdreno.h"
#include "YogaCxVote.h"
#include "YogaGpuBringup.h"
#include "YogaKeySession.h"
#include "YogaWatchdogStatus.h"
#include "YogaBurst.h"
struct Seed {
    uint64_t bytes = 64ULL << 30;
    uint8_t first[4096];
    const uint8_t *find(uint64_t i) { return i ? nullptr : first; }
};
struct Descriptor {
    uint8_t data[8192];
    uint64_t available = sizeof(data);
    uint64_t readBytes(uint64_t at, void *p, uint64_t n) {
        if (n > available - at) n = available - at;
        memcpy(p, data + at, n);
        return n;
    }
    uint64_t writeBytes(uint64_t at, const void *p, uint64_t n) {
        assert(at + n <= sizeof(data));
        memcpy(data + at, p, n);
        return n;
    }
};
#include "YogaReadCache.h"
// Deterministic test digest for fault injection only. Kernel uses libkern SHA256.
struct SHA256_CTX { uint32_t x; };
static void SHA256_Init(SHA256_CTX *c) { c->x = 1; }
static void SHA256_Update(SHA256_CTX *c, const void *p, size_t n) {
    for (size_t i = 0; i < n; ++i) c->x = 33 * c->x + static_cast<const uint8_t *>(p)[i];
}
static void SHA256_Final(uint8_t *p, SHA256_CTX *c) { memset(p, 0, 32); memcpy(p, c, 4); }
extern "C" uint64_t xhci_now_us() { return 0; }
#include "YogaDataJournal.h"
#include "YogaDataStore.h"
static uint8_t disk[64][4096];
static constexpr uint32_t kTestStoreBlocks = 2100;
static uint8_t storeMedia[kTestStoreBlocks][4096];
static bool storeActive = false, storeOpenOk = true, denyJournalReads = false;
static uint32_t seededExtentPages;
static int failStoreWriteBlock = -1, failStoreReadBlock = -1;
static unsigned failStoreSyncAt = 0, storeSyncCalls = 0, storeWriteCalls = 0, storeReadCalls = 0;
bool yogaRootsReady() { return false; }
bool yogaStoreOpen(bool &enabled, uint32_t &seededPages) {
    if (!storeOpenOk) return false;
    enabled = storeActive;
    seededPages = seededExtentPages;
    return true;
}
bool yogaStoreIO(bool write, uint32_t block, uint8_t *p, uint32_t n) {
    assert(storeActive && block >= 1 && n >= 1 && n <= 16 && block + n <= kTestStoreBlocks - 1);
    if (write) {
        ++storeWriteCalls;
        if (failStoreWriteBlock >= 0 &&
            int(block) <= failStoreWriteBlock && failStoreWriteBlock < int(block + n))
            return false;
        memcpy(storeMedia[block], p, n * 4096);
    } else {
        ++storeReadCalls;
        if (failStoreReadBlock >= 0 &&
            int(block) <= failStoreReadBlock && failStoreReadBlock < int(block + n))
            return false;
        memcpy(p, storeMedia[block], n * 4096);
    }
    return true;
}
bool yogaStoreSync() {
    assert(storeActive);
    ++storeSyncCalls;
    if (failStoreSyncAt && storeSyncCalls == failStoreSyncAt) return false;
    return true;
}
static int fail = -1;
static unsigned readCount, failRead;
static unsigned statusMode,statusCursor;
static bool persist=true;
void dellDataStatus(unsigned mode,unsigned cursor) {statusMode=mode;statusCursor=cursor;}
bool yogaJournalOpen(bool &enabled) { enabled = persist; return true; }
bool yogaJournalIO(bool write, uint32_t block, uint8_t *p, uint32_t n) {
    assert(!seededExtentPages); // The V2 path may check anchors but never replay or append.
    assert(block && n && n<=16);
    assert(!(write && storeActive));
    if (!write && denyJournalReads) return false;
    if (!write && ++readCount==failRead) return false;
    if (block==YogaDataJournal::end-3) {
        assert(n==3 && !write); memset(p,0,3*4096); return true;
    }
    assert(block+n<=64);
    if (write && int(block) == fail) return false;
    if (write) memcpy(disk[block], p, n * 4096);
    else memcpy(p, disk[block], n * 4096);
    return true;
}

static void prefetchTests() {
    Seed seed={}; YogaDataOverlay cow; uint8_t id[32]={};
    memset(disk,0,sizeof disk); budget=1000;
    YogaDataJournal writer;
    assert(writer.open(seed,cow,id));
    uint8_t body[65536]; memset(body,9,sizeof body);
    YogaDataJournal::Span data{body}; bool oom=false;
    assert(writer.transfer(seed,cow,id,&data,true,0,sizeof body,oom)==sizeof body);
    writer.clear(); cow.clear();
    auto replay=[&](bool expected,unsigned calls) {
        readCount=0; YogaDataJournal j;
        assert(j.open(seed,cow,id)==expected && j.reads==calls && calls==readCount);
        if(expected) assert(j.records==1 && j.cursor==18);
        cow.clear(); j.clear(); assert(!allocated);
    };
    replay(true,2);
    denyCache=true; replay(true,18); denyCache=false;
    failRead=1; replay(false,1); failRead=2; replay(false,2); failRead=0;
    for(unsigned byte : {0u,8u,13u,18u,24u,56u}) {
        disk[1][byte]^=1;
        readCount=0; YogaDataJournal j;
        assert(!j.open(seed,cow,id)); cow.clear();j.clear();
        disk[1][byte]^=1;
    }
    YogaDataJournal last; last.cursor=last.end-3;
    assert(last.open(seed,cow,id) && last.reads==1);last.clear();
    memset(disk,0,sizeof disk);assert(!allocated);
}

static void journalTests() {
    Seed s = {};
    uint8_t id[32] = {};
    Descriptor b;
    YogaDataOverlay cow;
    bool oom = false;
    budget = 100;
    auto boot = [&](bool valid) {
        YogaDataJournal j;
        assert(j.open(s, cow, id) == valid);
        if (valid && j.cursor == 1) {
            memset(b.data, 7, sizeof(b.data));
            disk[3][0] = 42;
            assert(j.transfer(s, cow, id, &b, true, 3584, 1024, oom) == 1024);
            assert(!disk[3][0]);
            fail = 3;
            assert(!j.transfer(s, cow, id, &b, true, 8192, 8192, oom));
            assert(!j.transfer(s, cow, id, &b, false, 0, 512, oom));
        } else if (valid) {
            assert(j.cursor == 3);
            assert(j.transfer(s, cow, id, &b, false, 0, 8192, oom) == 8192);
            assert(!b.data[3583] && b.data[3584] == 7 && b.data[4607] == 7 && !b.data[4608]);
            static_assert(YogaDataJournal::end == 1048575, "4 GiB with trailing anchor");
            j.cursor = YogaDataJournal::end - 1;
            assert(!j.transfer(s, cow, id, &b, true, 0, 512, oom));
        }
        cow.clear(); j.clear();
        assert(!allocated);
    };
    boot(true); boot(true);
    id[1] = 1; boot(false);
    id[1] = 0; disk[2][0] ^= 1; boot(false);
}
// An incomplete record must never become a successful append. A crash
// before header commit leaves an empty block, even with payload in its tail.
static void setupRecoveryTests() {
    Seed seed={};
    Descriptor b={};
    YogaDataOverlay cow;
    bool oom=false;
    uint8_t id[32]={};
    auto restart=[&](bool expect,unsigned next){
        cow.clear();assert(!allocated);
        budget=100;statusMode=statusCursor=0;
        YogaDataJournal j;
        assert(j.open(seed,cow,id)==expect);
        assert(statusMode==(expect ? (persist ? 2u:1u) : 3u));
        if(expect)assert(j.cursor==next && statusCursor==next);
        return j;
    };
    memset(disk,0,sizeof disk);persist=false;fail=-1;
    auto j=restart(true,1);
    memset(b.data,9,sizeof b.data);
    assert(j.transfer(seed,cow,id,&b,true,0,4096,oom)==4096);
    assert(!disk[1][0] && statusMode==1);
    j.clear();
    persist=true;j=restart(true,1);
    memset(b.data,7,sizeof b.data);
    assert(j.transfer(seed,cow,id,&b,true,4096,4096,oom)==4096);
    assert(statusMode==2 && statusCursor==3);
    // Failing the next header after a durable payload must leave the
    // committed cursor unchanged. A subsequent short write seals its tail.
    fail=3;memset(b.data,4,sizeof b.data);
    assert(!j.transfer(seed,cow,id,&b,true,0,8192,oom));
    assert(statusMode==3 && statusCursor==3 && disk[4][0]==4 && !disk[3][0]);
    j.clear();fail=-1;j=restart(true,3);
    assert(j.transfer(seed,cow,id,&b,false,0,8192,oom)==8192);
    assert(b.data[0]==0 && b.data[4096]==7);
    memset(b.data,5,512);
    assert(j.transfer(seed,cow,id,&b,true,0,512,oom)==512);
    assert(statusCursor==5 && !disk[5][0]);
    j.clear();j=restart(true,5);
    assert(j.transfer(seed,cow,id,&b,false,0,8192,oom)==8192);
    assert(b.data[511]==5 && !b.data[512] && b.data[4096]==7);
    j.clear();
    id[0]=1;j=restart(false,0);j.clear();id[0]=0;
    disk[1][3]^=1;j=restart(false,0);j.clear();
    cow.clear();assert(!allocated && !oom);
    puts("PASS Setup Data volatile boot, commit, recovery after missing header, shorter append, replay, different seed and torn record");
}
static void dataStoreTests() {
    Seed seed = {};
    memset(seed.first, 0x33, 4096);
    uint8_t id[32] = {};
    id[0] = 0x5a; id[31] = 0xa5;
    memset(disk, 0, sizeof disk);
    memset(storeMedia, 0, sizeof storeMedia);
    persist = true;
    storeActive = false;
    storeOpenOk = true;
    denyJournalReads = false;
    fail = -1;
    failRead = 0;
    failStoreWriteBlock = failStoreReadBlock = -1;
    failStoreSyncAt = storeSyncCalls = storeWriteCalls = storeReadCalls = 0;
    budget = 100000;

    // 1. Seed a legacy journal with repeated overwrites, sub-page 512B writes, and multi-page writes.
    {
        YogaDataOverlay cow;
        YogaDataJournal j;
        assert(j.open(seed, cow, id));
        uint8_t buf[16384];
        YogaDataJournal::Span span{buf};
        bool oom = false;
        memset(buf, 0x11, 16384);
        assert(j.transfer(seed, cow, id, &span, true, 0, 16384, oom) == 16384);
        for (uint8_t v : {uint8_t(0x22), uint8_t(0x44), uint8_t(0x77)}) {
            memset(buf, v, 4096);
            assert(j.transfer(seed, cow, id, &span, true, 4096, 4096, oom) == 4096);
        }
        memset(buf, 0x99, 512);
        assert(j.transfer(seed, cow, id, &span, true, 512, 512, oom) == 512);
        memset(buf, 0xab, 1024);
        assert(j.transfer(seed, cow, id, &span, true, 10ULL * 4096 + 1536, 1024, oom) == 1024);
        assert(j.cursor == 16);
        j.clear();
        cow.clear();
        assert(!allocated);
    }
    uint8_t journalSnapshot[sizeof disk];
    memcpy(journalSnapshot, disk, sizeof disk);

    auto configure = [](YogaDataStore &st) {
        st.totalBlocks = 1029; // 0 anchor, 1 super, 2 dir (1024 slots), 3..1026 data, 1027 pad, 1028 anchor
        st.dirStart = 2;
        st.dirBlocks = 1;
        st.dataStart = 3;
        st.maxSlots = 1024;
        st.cacheSets = 2; // 8 cached pages (4-way) to exercise eviction heavily
    };

    // 2. Simulate power-loss mid-migration (before block 1 YOGASUP1 superblock write):
    //    must fail closed, leave journal untouched, and cleanly re-migrate on the next boot.
    storeActive = true;
    failStoreWriteBlock = 1;
    {
        YogaDataOverlay cow;
        YogaDataJournal j;
        YogaDataStore st;
        configure(st);
        assert(!st.open(seed, cow, j, id));
        assert(statusMode == 3 && !storeMedia[1][0]);
        assert(!memcmp(disk, journalSnapshot, sizeof disk));
        st.clear();
        j.clear();
        cow.clear();
        assert(!allocated);
    }
    failStoreWriteBlock = -1;

    // 3. Complete lossless migration, verify temporary YogaDataOverlay RAM is freed,
    //    and perform extensive overwrites + new writes with 4-way cache eviction.
    {
        YogaDataOverlay cow;
        YogaDataJournal j;
        YogaDataStore st;
        configure(st);
        assert(st.open(seed, cow, j, id));
        // Only 5 unique dirty pages (0, 1, 2, 3, 10) out of 15 cumulative journal blocks!
        assert(st.migratedThisBoot && st.allocatedSlots == 5 && st.initialSlots == 5);
        assert(st.importedRecords == 6 && st.importedBlocks == 15);
        assert(cow.resident == 0 && statusMode == 4 && statusCursor == 6);

        uint8_t ioBuf[32768];
        YogaDataJournal::Span span{ioBuf};
        bool oom = false;
        memset(ioBuf, 0, sizeof ioBuf);
        assert(st.transfer(seed, cow, j, id, &span, false, 0, 16384, oom) == 16384);
        assert(ioBuf[0] == 0x11 && ioBuf[512] == 0x99 && ioBuf[1023] == 0x99 && ioBuf[1024] == 0x11);
        assert(ioBuf[4096] == 0x77 && ioBuf[8191] == 0x77 && ioBuf[8192] == 0x11 && ioBuf[12288] == 0x11);

        memset(ioBuf, 0, 4096);
        assert(st.transfer(seed, cow, j, id, &span, false, 10ULL * 4096, 4096, oom) == 4096);
        assert(ioBuf[1535] == 0 && ioBuf[1536] == 0xab && ioBuf[2559] == 0xab && ioBuf[2560] == 0);
        // Unmodified page 5 reads zeros; unmodified page 0 was modified, check high unmodified page:
        assert(st.transfer(seed, cow, j, id, &span, false, 500ULL * 4096, 4096, oom) == 4096);
        assert(ioBuf[0] == 0 && ioBuf[4095] == 0);

        // Overwrite page 1 fifty times: allocatedSlots MUST stay 5!
        for (unsigned iter = 0; iter < 50; ++iter) {
            memset(ioBuf, int(0xc0 + (iter & 15)), 4096);
            assert(st.transfer(seed, cow, j, id, &span, true, 4096, 4096, oom) == 4096 && !oom);
            assert(st.allocatedSlots == 5 && statusMode == 4 && statusCursor == 6);
        }

        // Write 40 distinct new pages (5x the 8-page cache!) across a 64 GiB offset (> 32-bit byte offset).
        const uint64_t highBase = 40ULL * 1024 * 1024 * 1024; // 40 GiB offset
        for (unsigned p = 0; p < 40; ++p) {
            memset(ioBuf, int((p * 7 + 3) & 0xff), 4096);
            assert(st.transfer(seed, cow, j, id, &span, true, highBase + uint64_t(p) * 4096, 4096, oom) == 4096);
        }
        assert(st.allocatedSlots == 45 && statusCursor == 46);
        // Sub-page 512-byte merge onto evicted page (highBase + 0):
        memset(ioBuf, 0xee, 512);
        assert(st.transfer(seed, cow, j, id, &span, true, highBase + 1024, 512, oom) == 512);
        assert(st.allocatedSlots == 45);

        // Coalesced 8-page (32 KiB) read across evicted pages:
        memset(ioBuf, 0, sizeof ioBuf);
        assert(st.transfer(seed, cow, j, id, &span, false, highBase, 32768, oom) == 32768);
        assert(ioBuf[0] == 3 && ioBuf[1023] == 3 && ioBuf[1024] == 0xee && ioBuf[1535] == 0xee && ioBuf[1536] == 3);
        for (unsigned p = 1; p < 8; ++p)
            assert(ioBuf[p * 4096] == uint8_t((p * 7 + 3) & 0xff));

        // Legacy journal was NEVER modified by even 1 byte!
        assert(!memcmp(disk, journalSnapshot, sizeof disk));
        st.clear();
        j.clear();
        cow.clear();
        assert(!allocated);
    }

    // 4. Subsequent boot (resumed): forbid ALL legacy journal body reads to prove
    //    boot does NOT replay the 4 GiB journal and opens in O(dirBlocks) reads!
    denyJournalReads = true;
    {
        // Also simulate an interrupted crash allocation leaving an out-of-order sector entry in dir block 0:
        auto *dirWords = reinterpret_cast<uint32_t *>(storeMedia[2]);
        assert(dirWords[44] != 0 && dirWords[45] == 0);
        dirWords[48] = YogaDataStore::kDirValidBit | 999u; // torn tail entry after zero at [45]

        YogaDataOverlay cow;
        YogaDataJournal j;
        YogaDataStore st;
        configure(st);
        storeReadCalls = 0;
        assert(st.open(seed, cow, j, id));
        assert(!st.migratedThisBoot && st.allocatedSlots == 45 && storeReadCalls == 2);
        assert(dirWords[48] == 0); // healed on disk!

        uint8_t check[4096] = {};
        YogaDataJournal::Span span{check};
        bool oom = false;
        const uint64_t highBase = 40ULL * 1024 * 1024 * 1024;
        assert(st.transfer(seed, cow, j, id, &span, false, highBase, 4096, oom) == 4096);
        assert(check[0] == 3 && check[1024] == 0xee && check[2000] == 3);
        assert(st.transfer(seed, cow, j, id, &span, false, 4096, 4096, oom) == 4096);
        assert(check[0] == uint8_t(0xc0 + (49 & 15)));

        // Corrupt directory entry (invalid bit missing) must be refused on open:
        st.clear(); j.clear(); cow.clear();
        dirWords[10] &= ~YogaDataStore::kDirValidBit;
        assert(!st.open(seed, cow, j, id) && statusMode == 3);
        st.clear(); j.clear(); cow.clear();
        dirWords[10] |= YogaDataStore::kDirValidBit;

        // Wrong seed ID must be refused without touching store:
        uint8_t wrongSeed[32] = {};
        assert(!st.open(seed, cow, j, wrongSeed) && statusMode == 3);
        st.clear(); j.clear(); cow.clear();
        assert(!allocated);
    }

    // 5. Store capacity boundary: when all maxSlots are allocated, overwrites of
    //    existing mapped pages STILL succeed, while allocating a new page fails closed.
    {
        YogaDataOverlay cow;
        YogaDataJournal j;
        YogaDataStore st;
        configure(st);
        assert(st.open(seed, cow, j, id));
        uint8_t pageBuf[4096];
        YogaDataJournal::Span span{pageBuf};
        bool oom = false;
        for (uint32_t s = st.allocatedSlots; s < st.maxSlots; ++s) {
            memset(pageBuf, int(s & 0xff), 4096);
            assert(st.transfer(seed, cow, j, id, &span, true, (2000ULL + s) * 4096, 4096, oom) == 4096);
        }
        assert(st.allocatedSlots == st.maxSlots);
        // Overwriting already-mapped page 1 at 100% slot occupancy STILL succeeds!
        memset(pageBuf, 0x5c, 4096);
        assert(st.transfer(seed, cow, j, id, &span, true, 4096, 4096, oom) == 4096);
        // Allocating 1 more unmapped page fails closed and poisons future I/O:
        assert(st.transfer(seed, cow, j, id, &span, true, 999999ULL * 4096, 4096, oom) == 0);
        assert(statusMode == 3 && st.failed);
        assert(st.transfer(seed, cow, j, id, &span, false, 4096, 4096, oom) == 0);
        st.clear(); j.clear(); cow.clear();
        assert(!allocated);
    }

    denyJournalReads = false;
    storeActive = false;
    memset(disk, 0, sizeof disk);
    memset(storeMedia, 0, sizeof storeMedia);
    puts("PASS 16 GiB YogaDataStore migration, power-loss retry, O(1) resume, in-place overwrite, 4-way cache eviction and corruption guards");
}

static void seededStoreTests() {
    using Store = YogaDataStore;
    namespace L = DellStoreLayout;
    Seed seed{};
    uint8_t id[32] = {0x37};
    YogaDataOverlay cow;
    YogaDataJournal journal;
    Store st;
    st.cacheSets = 0;
    storeActive = persist = true;
    storeWriteCalls = 0;
    const auto reject = [&]() {
        const auto before = storeWriteCalls;
        assert(!st.open(seed, cow, journal, id));
        assert(storeWriteCalls == before && !st.migratedThisBoot && statusMode == 3);
        st.clear();
        assert(!allocated);
    };
    // Minimal whole-cluster store, then a partial second directory page.
    for (const uint32_t pages : {L::kPagesPerCluster, L::kEntriesPerPage + L::kPagesPerCluster}) {
        seededExtentPages = pages;
        memset(storeMedia, 0, sizeof(storeMedia));
        memset(storeMedia[pages-1], 0xac, L::kPageBytes);
        reject(); // Blank V2 must not migrate the existing V1 journal.
        Store::Superblock sb{};
        memcpy(sb.magic, "YOGASUP2", 8);
        sb.version = 2;
        sb.totalBlocks = pages;
        sb.dirStart = L::kDirStart;
        sb.dirBlocks = pages == L::kPagesPerCluster ? 1 : 2;
        sb.dataStart = sb.dirStart + sb.dirBlocks;
        sb.maxSlots = pages - sb.dataStart - 1;
        memcpy(sb.seed, id, sizeof(id));
        const auto commit = [&]() {
            sb.crc32 = Store::crc32(reinterpret_cast<const uint8_t *>(&sb),
                                    sizeof(sb) - sizeof(sb.crc32));
            memcpy(storeMedia[1], &sb, sizeof(sb));
        };
        commit(); reject(); // No initial pages.
        sb.initialSlots = 1;
        commit(); reject(); // Missing initial page.
        Store::putLe32(storeMedia[sb.dirStart], Store::kDirValidBit);
        sb.importedRecords = 1;
        commit(); reject(); // Journal metadata belongs only to V1.
        sb.importedRecords = 0;
        sb.version = 1;
        commit(); reject();
        sb.version = 2;
        --sb.maxSlots;
        commit(); reject(); // Valid checksum but a geometry inconsistent with the anchors.
        ++sb.maxSlots;
        commit();
        storeMedia[1][0] ^= 1;
        reject();
        storeMedia[1][0] ^= 1;
        auto &padding = storeMedia[sb.dataStart - 1][L::kPageBytes - 1];
        padding = 1;
        reject();
        padding = 0;
        persist = false;
        reject(); // Journal identity validation still required.
        persist = true;
        memset(storeMedia[sb.dataStart], 0x5b, L::kPageBytes);
        assert(st.open(seed, cow, journal, id) && st.seededStore && !st.migratedThisBoot);
        assert(st.maxSlots == sb.maxSlots && st.allocatedSlots == 1 && st.initialSlots == 1);
        uint8_t bytes[L::kPageBytes] = {};
        YogaDataJournal::Span span{bytes};
        bool oom = false;
        assert(st.transfer(seed, cow, journal, id, &span, false, 0, sizeof(bytes), oom) == sizeof(bytes));
        assert(bytes[0] == 0x5b);
        for (uint64_t page = 1; page < sb.maxSlots; ++page) {
            bytes[0] = uint8_t(page);
            assert(st.transfer(seed, cow, journal, id, &span, true, page * sizeof(bytes),
                               sizeof(bytes), oom) == sizeof(bytes));
        }
        assert(st.allocatedSlots == sb.maxSlots && storeMedia[pages-2][0] == uint8_t(sb.maxSlots-1));
        assert(storeMedia[pages-1][0] == 0xac);
        st.clear();
        assert(st.open(seed, cow, journal, id) && st.allocatedSlots == sb.maxSlots);
        st.clear();
        assert(!allocated && st.totalBlocks == L::kStoreV1Blocks);
    }
    seededExtentPages = 0;
    storeActive = false;
    memset(storeMedia, 0, sizeof(storeMedia));
    puts("PASS seeded V2 isolation, geometry, final partial directory, in-place I/O and resume");
}

struct ApfsSeed {
    uint64_t bytes = 128ULL * 4096ULL;
    uint8_t pages[32][4096];
    const uint8_t *find(uint64_t i) const {
        return i < 32 ? pages[i] : nullptr;
    }
};

static void sealApfsObj(uint8_t *blk, uint64_t oid, uint64_t xid, uint32_t type) {
    YogaDataStore::putLe64(blk + 8, oid);
    YogaDataStore::putLe64(blk + 16, xid);
    YogaDataStore::putLe32(blk + 24, type);
    YogaDataStore::putLe32(blk + 28, 0);
    YogaDataStore::putLe64(blk, YogaDataStore::apfsFletcher64(blk));
    assert(YogaDataStore::apfsValidObject(blk));
}

static void buildSyntheticApfsSeed(ApfsSeed &seed, const char *volName, uint16_t initialRole) {
    seed.bytes = 128ULL * 4096ULL;
    memset(seed.pages, 0, sizeof(seed.pages));
    // Layout:
    //   0: block-0 NXSB (xid=10 -> APSB at block 11, role=0x0000)
    //   2..7: xp_desc ring (6 blocks, base=2):
    //     2: checkpoint_map (xid=12 -> ephemeral block 8)
    //     3: NXSB (xid=12 -> omap 12 -> internal 13 -> leaf 14 -> APSB 15)
    //     4: checkpoint_map with TORN/stale xid=9 (must invalidate xid=13!)
    //     5: NXSB (xid=13 -> APSB 19, MUST NOT be selected because block 4 is stale!)
    //   8: ephemeral spaceman stub (xid=12)
    //   9: omap_phys (xid=10 -> leaf 10)
    //  10: omap leaf (xid=10: fs_oid=1026 -> paddr=11)
    //  11: old APSB (xid=10, volName, initialRole)
    //  12: omap_phys (xid=12 -> root internal 13)
    //  13: omap root internal B-tree node (xid=12 -> child leaf 14)
    //  14: omap leaf B-tree node (xid=12: fs_oid=1026 -> paddr=15)
    //  15: active APSB (xid=12, volName, initialRole)
    //  19: torn-checkpoint APSB (xid=13, volName, initialRole)

    auto makeApsb = [&](uint32_t pblk, uint64_t xid) {
        uint8_t *b = seed.pages[pblk];
        memcpy(b + 32, "APSB", 4);
        strcpy(reinterpret_cast<char *>(b + 704), volName);
        YogaDataStore::putLe16(b + 964, initialRole);
        sealApfsObj(b, 1026, xid, 0x0000000du);
    };
    makeApsb(11, 10);
    makeApsb(15, 12);
    makeApsb(19, 13);

    // Block 10: single-level fixed-KV root+leaf omap node for xid=10 (1026 -> 11)
    {
        uint8_t *b = seed.pages[10];
        YogaDataStore::putLe16(b + 32, 0x0007u); // BTNODE_ROOT | BTNODE_LEAF | BTNODE_FIXED_KV_SIZE
        YogaDataStore::putLe16(b + 34, 0);
        YogaDataStore::putLe32(b + 36, 1);
        YogaDataStore::putLe16(b + 40, 0);
        YogaDataStore::putLe16(b + 42, 64);
        // TOC entry 0 at 56: kOff=0, vOff=16 (valEnd = 4056 -> vPos = 4040)
        YogaDataStore::putLe16(b + 56, 0);
        YogaDataStore::putLe16(b + 58, 16);
        // Key at 56 + 64 = 120: oid=1026, xid=10
        YogaDataStore::putLe64(b + 120, 1026);
        YogaDataStore::putLe64(b + 128, 10);
        // Val at 4040: flags=0, size=4096, paddr=11
        YogaDataStore::putLe32(b + 4040, 0);
        YogaDataStore::putLe32(b + 4044, 4096);
        YogaDataStore::putLe64(b + 4048, 11);
        sealApfsObj(b, 10, 10, 0x80000002u);
    }
    // Block 9: omap_phys for xid=10 -> tree 10
    {
        uint8_t *b = seed.pages[9];
        YogaDataStore::putLe64(b + 48, 10);
        sealApfsObj(b, 9, 10, 0x8000000bu);
    }

    // Block 14: non-root fixed-KV leaf omap node for xid=12 (1026 -> 15)
    {
        uint8_t *b = seed.pages[14];
        YogaDataStore::putLe16(b + 32, 0x0006u); // BTNODE_LEAF | BTNODE_FIXED_KV_SIZE
        YogaDataStore::putLe16(b + 34, 0);
        YogaDataStore::putLe32(b + 36, 2);
        YogaDataStore::putLe16(b + 40, 0);
        YogaDataStore::putLe16(b + 42, 64);
        // Entry 0: oid=500, xid=12 -> paddr=99
        YogaDataStore::putLe16(b + 56, 0);
        YogaDataStore::putLe16(b + 58, 16);
        YogaDataStore::putLe64(b + 120, 500);
        YogaDataStore::putLe64(b + 128, 12);
        YogaDataStore::putLe32(b + 4080, 0);
        YogaDataStore::putLe32(b + 4084, 4096);
        YogaDataStore::putLe64(b + 4088, 99);
        // Entry 1: oid=1026, xid=12 -> paddr=15
        YogaDataStore::putLe16(b + 60, 16);
        YogaDataStore::putLe16(b + 62, 32);
        YogaDataStore::putLe64(b + 136, 1026);
        YogaDataStore::putLe64(b + 144, 12);
        YogaDataStore::putLe32(b + 4064, 0);
        YogaDataStore::putLe32(b + 4068, 4096);
        YogaDataStore::putLe64(b + 4072, 15);
        sealApfsObj(b, 14, 12, 0x80000003u);
    }
    // Block 13: 2-level root internal B-tree node (BTNODE_ROOT | BTNODE_FIXED_KV_SIZE) -> child 14
    {
        uint8_t *b = seed.pages[13];
        YogaDataStore::putLe16(b + 32, 0x0005u); // BTNODE_ROOT | BTNODE_FIXED_KV_SIZE
        YogaDataStore::putLe16(b + 34, 1);
        YogaDataStore::putLe32(b + 36, 1);
        YogaDataStore::putLe16(b + 40, 0);
        YogaDataStore::putLe16(b + 42, 64);
        // Entry 0: min key (500, 12) -> child paddr 14 at valEnd(4056) - 8 = 4048
        YogaDataStore::putLe16(b + 56, 0);
        YogaDataStore::putLe16(b + 58, 8);
        YogaDataStore::putLe64(b + 120, 500);
        YogaDataStore::putLe64(b + 128, 12);
        YogaDataStore::putLe64(b + 4048, 14);
        sealApfsObj(b, 13, 12, 0x80000002u);
    }
    // Block 12: omap_phys for xid=12 -> tree 13
    {
        uint8_t *b = seed.pages[12];
        YogaDataStore::putLe64(b + 48, 13);
        sealApfsObj(b, 12, 12, 0x8000000bu);
    }
    // Block 8: ephemeral object for xid=12
    sealApfsObj(seed.pages[8], 0x400, 12, 0x40000005u);
    // Block 2: checkpoint_map_phys_t for xid=12 -> ephemeral block 8
    {
        uint8_t *b = seed.pages[2];
        YogaDataStore::putLe32(b + 32, 1); // LAST
        YogaDataStore::putLe32(b + 36, 1); // cpm_count = 1
        YogaDataStore::putLe64(b + 40 + 32, 8); // cpm_paddr = 8
        sealApfsObj(b, 2, 12, 0x4000000cu);
    }
    // Block 4: stale checkpoint_map_phys_t (xid=9 != 13) preceding torn NXSB at block 5
    {
        uint8_t *b = seed.pages[4];
        YogaDataStore::putLe32(b + 32, 1);
        YogaDataStore::putLe32(b + 36, 0);
        sealApfsObj(b, 4, 9, 0x4000000cu);
    }

    auto makeNxsb = [&](uint32_t pblk, uint64_t xid, uint64_t omapOid, uint32_t descIdx, uint32_t descLen) {
        uint8_t *b = seed.pages[pblk];
        memcpy(b + 32, "NXSB", 4);
        YogaDataStore::putLe32(b + 36, 4096);
        YogaDataStore::putLe64(b + 40, 128);
        YogaDataStore::putLe32(b + 104, 6); // xp_desc_blocks = 6
        YogaDataStore::putLe64(b + 112, 2); // xp_desc_base = 2
        YogaDataStore::putLe32(b + 136, descIdx);
        YogaDataStore::putLe32(b + 140, descLen);
        YogaDataStore::putLe64(b + 160, omapOid);
        YogaDataStore::putLe32(b + 180, 100); // nx_max_file_systems (176 is nx_test_type=0!)
        YogaDataStore::putLe64(b + 184, 1026);
        sealApfsObj(b, 1, xid, 0x40000001u);
    };
    makeNxsb(0, 10, 9, 0, 1);
    makeNxsb(3, 12, 12, 0, 2); // ring index 0..1 -> blocks 2 (map) and 3 (NXSB)
    makeNxsb(5, 13, 12, 2, 2); // ring index 2..3 -> blocks 4 (stale map!) and 5 (torn NXSB)
}

static void apfsDataRoleTests() {
    uint8_t id[32] = {};
    id[0] = 0x77; id[31] = 0x88;
    auto configure = [](YogaDataStore &st) {
        st.totalBlocks = 1029;
        st.dirStart = 2;
        st.dirBlocks = 1;
        st.dataStart = 3;
        st.maxSlots = 1024;
        st.cacheSets = 2;
    };

    // 1. 16 GiB YogaDataStore: clears active split-container checkpoint (xid=12, block 15) from
    //    0x0040 -> 0x0000, skips torn checkpoint (xid=13, block 19) and older block-0 checkpoint
    //    (xid=10, block 11), and performs ZERO writes on subsequent boot (idempotent).
    {
        ApfsSeed seed;
        buildSyntheticApfsSeed(seed, "Data", 0x0040u);
        memset(disk, 0, sizeof disk);
        memset(storeMedia, 0, sizeof storeMedia);
        persist = true;
        storeActive = true;
        storeOpenOk = true;
        denyJournalReads = false;
        fail = -1;
        failRead = 0;
        failStoreWriteBlock = failStoreReadBlock = -1;
        failStoreSyncAt = storeSyncCalls = storeWriteCalls = storeReadCalls = 0;
        budget = 100000;

        YogaDataOverlay cow;
        YogaDataJournal j;
        YogaDataStore st;
        configure(st);
        assert(st.open(seed, cow, j, id));
        assert(st.migratedThisBoot && st.allocatedSlots == 1 && statusMode == 4);

        uint8_t check[4096] = {};
        YogaDataJournal::Span span{check};
        bool oom = false;
        assert(st.transfer(seed, cow, j, id, &span, false, 15ULL * 4096, 4096, oom) == 4096);
        assert(YogaDataStore::getLe16(check + 964) == 0x0000u);
        assert(YogaDataStore::apfsValidObject(check));
        // Older xid=10 APSB (block 11) and torn xid=13 APSB (block 19) untouched:
        assert(st.transfer(seed, cow, j, id, &span, false, 11ULL * 4096, 4096, oom) == 4096);
        assert(YogaDataStore::getLe16(check + 964) == 0x0040u);
        assert(st.transfer(seed, cow, j, id, &span, false, 19ULL * 4096, 4096, oom) == 4096);
        assert(YogaDataStore::getLe16(check + 964) == 0x0040u);
        st.clear(); j.clear(); cow.clear();
        assert(!allocated);

        // Second boot: resumed, apfs_role already 0x0000 -> zero store writes!
        storeWriteCalls = 0;
        assert(st.open(seed, cow, j, id));
        assert(!st.migratedThisBoot && st.allocatedSlots == 1 && storeWriteCalls == 0);
        memset(check, 0, sizeof check);
        assert(st.transfer(seed, cow, j, id, &span, false, 15ULL * 4096, 4096, oom) == 4096);
        assert(YogaDataStore::getLe16(check + 964) == 0x0000u && YogaDataStore::apfsValidObject(check));
        st.clear(); j.clear(); cow.clear();
        assert(!allocated);

        // Read fault during APFS inspection on resumed store must fail closed without leaks:
        failStoreReadBlock = 3; // dataStart(3) + slot(1) - 1 = block 3 (mapped APSB slot!)
        assert(!st.open(seed, cow, j, id) && statusMode == 3 && st.failed);
        st.clear(); j.clear(); cow.clear();
        failStoreReadBlock = -1;
        assert(!allocated);
    }

    // 2. Clean Data seed already at role 0x0000 allocates ZERO slots:
    {
        ApfsSeed seed;
        buildSyntheticApfsSeed(seed, "Data", 0x0000u);
        memset(disk, 0, sizeof disk);
        memset(storeMedia, 0, sizeof storeMedia);
        storeActive = true;
        YogaDataOverlay cow;
        YogaDataJournal j;
        YogaDataStore st;
        configure(st);
        assert(st.open(seed, cow, j, id));
        assert(st.allocatedSlots == 0);
        st.clear(); j.clear(); cow.clear();
        assert(!allocated);
    }

    // 3. Non-"Data" volume (e.g. "AppCryptex") with role 0x0040 must NOT be modified:
    {
        ApfsSeed seed;
        buildSyntheticApfsSeed(seed, "AppCryptex", 0x0040u);
        memset(disk, 0, sizeof disk);
        memset(storeMedia, 0, sizeof storeMedia);
        storeActive = true;
        YogaDataOverlay cow;
        YogaDataJournal j;
        YogaDataStore st;
        configure(st);
        assert(st.open(seed, cow, j, id));
        assert(st.allocatedSlots == 0);
        st.clear(); j.clear(); cow.clear();
        assert(!allocated);
    }

    // 4. Fallback YogaDataJournal (!storeEnabled) path also clears Data role 0x0040 -> 0x0000:
    {
        ApfsSeed seed;
        buildSyntheticApfsSeed(seed, "Data", 0x0040u);
        memset(disk, 0, sizeof disk);
        storeActive = false;
        persist = true;
        YogaDataOverlay cow;
        YogaDataJournal j;
        YogaDataStore st;
        assert(st.open(seed, cow, j, id));
        uint8_t check[4096] = {};
        YogaDataJournal::Span span{check};
        bool oom = false;
        assert(st.transfer(seed, cow, j, id, &span, false, 15ULL * 4096, 4096, oom) == 4096);
        assert(YogaDataStore::getLe16(check + 964) == 0x0000u && YogaDataStore::apfsValidObject(check));
        st.clear(); j.clear(); cow.clear();
        assert(!allocated);
    }

    storeActive = false;
    memset(disk, 0, sizeof disk);
    memset(storeMedia, 0, sizeof storeMedia);
    puts("PASS APFS Data volume role 0x0040 -> 0x0000 split-container checkpoint healing");
}
static void gpuBringupTests() {
    auto allocAligned = [](size_t n) -> uint8_t * {
        void *p = nullptr;
        assert(posix_memalign(&p, 4096, n) == 0 && p);
        memset(p, 0, n);
        return static_cast<uint8_t *>(p);
    };
    YogaGpuDmaArena arena{};
    arena.cb1TablesBytes = 128u * 1024u;
    arena.cb1TablesVa = allocAligned(arena.cb1TablesBytes);
    arena.cb1TablesPa = 0x90000000ULL;
    arena.gmuMiscVa = allocAligned(64u * 1024u);
    arena.gmuMiscPa = 0x90100000ULL;
    arena.icacheBytes = YogaGpuBringup::kGmuIcacheSize;
    arena.icacheVa = allocAligned(arena.icacheBytes);
    arena.cb0TablesBytes = 64u * 1024u;
    arena.cb0TablesVa = allocAligned(arena.cb0TablesBytes);
    arena.cb0TablesPa = 0x90200000ULL;
    arena.sqeVa = allocAligned(128u * 1024u);
    arena.sqePa = 0x90300000ULL;
    arena.rb0Va = allocAligned(32u * 1024u);
    arena.rb0Pa = 0x90400000ULL;
    arena.memptrsVa = allocAligned(4u * 1024u);
    arena.memptrsPa = 0x90500000ULL;
    arena.trapVa = allocAligned(4u * 1024u);
    arena.trapPa = 0x90501000ULL;
    arena.rtVa = allocAligned(64u * 1024u);
    arena.rtPa = 0x90600000ULL;

    // Synthetic gen70500 GMU firmware (ITCM + DTCM + icache blocks) and SQE firmware.
    uint8_t gmuFw[96] = {};
    auto put32 = [](uint8_t *p, uint32_t v) {
        p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); p[2] = uint8_t(v >> 16); p[3] = uint8_t(v >> 24);
    };
    put32(gmuFw + 0, 0x00000000u); put32(gmuFw + 4, 8u);
    put32(gmuFw + 16, 0x11111111u); put32(gmuFw + 20, 0x22222222u);
    put32(gmuFw + 24, 0x10007fdcu); put32(gmuFw + 28, 4u);
    put32(gmuFw + 40, 0x07050001u);
    put32(gmuFw + 44, 0x00004000u); put32(gmuFw + 48, 8u);
    put32(gmuFw + 60, 0xaaaa5555u); put32(gmuFw + 64, 0x5555aaaau);
    uint8_t sqeFw[20] = {};
    put32(sqeFw + 0, 0x00000705u);
    put32(sqeFw + 4, 0x12345678u);

    // Synthetic AOP cmd-db with all 8 required entries (gfx/gmxc/mx/cx/SH0/MC0/ACV/CN0).
    uint8_t cmdDb[4096] = {};
    put32(cmdDb + 4, 0x0c0330dbu);
    put32(cmdDb + 8, 1u | (0u << 16));          // slv_id=1, hdr_off=0
    put32(cmdDb + 12, 256u | (8u << 16));       // dat_off=256, cnt=8
    const char *keys[8] = {"gfx.lvl", "gmxc.lvl", "mx.lvl", "cx.lvl", "SH0", "MC0", "ACV", "CN0"};
    const uint32_t addrs[8] = {0x30000, 0x30004, 0x30008, 0x3000c, 0x40000, 0x40004, 0x40008, 0x4000c};
    constexpr uint32_t dataBase = 144u;
    for (unsigned i = 0; i < 8u; ++i) {
        uint8_t *ent = cmdDb + dataBase + 24u * i;
        memcpy(ent, keys[i], strlen(keys[i]));
        put32(ent + 16, addrs[i]);
        const uint16_t auxOff = uint16_t(i * 16u);
        put32(ent + 20, 8u | (uint32_t(auxOff) << 16));
        uint8_t *aux = cmdDb + dataBase + 256u + auxOff;
        if (i < 4u) {
            aux[0] = 0; aux[1] = 0;
            aux[2] = 56; aux[3] = 0;
            aux[4] = 64; aux[5] = 0;
            aux[6] = 128; aux[7] = 0;
        } else {
            put32(aux, 1000u);
        }
    }

    for (unsigned mode = 0; mode < 7u; ++mode) {
        uint32_t ccClk[8] = {0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u,
                             0x80000000u, 0x80000000u, 0x80000000u, 0x80000000u};
        uint32_t tcmRet = 0;
        uint32_t smmuScr0 = 0x002d0406u, smr5 = 0, s2cr5 = 0, smr0 = (mode == 1u ? 0x80000001u : 0u), s2cr0 = 0;
        uint32_t cb1Sctlr = 0, cb0Sctlr = 0;
        uint32_t cm3Reset = 1u, fwInit = 0u, hfiStatus = 0u, g2hInfo = 0u, gxPwr = 3u;
        uint32_t sqeCntl = 0u, rbWptr = 0u, rbRptr = 0u, itcm0 = 0u, dtcmVer = 0u;
        unsigned fenceStage = 0;

        auto readCc = [&](uint32_t off, uint32_t &out, uint64_t &esr) -> bool {
            esr = 0;
            for (unsigned i = 0; i < 8u; ++i)
                if (off == YogaGpuBringup::kClkOffsets[i]) { out = ccClk[i]; return true; }
            if (off == YogaGpuBringup::kCxMiscTcmRetOff) { out = tcmRet; return true; }
            out = 0u;
            return true;
        };
        auto writeCc = [&](uint32_t off, uint32_t v, uint64_t &esr) -> bool {
            esr = 0;
            for (unsigned i = 0; i < 8u; ++i) {
                if (off == YogaGpuBringup::kClkOffsets[i]) {
                    ccClk[i] = (v & 1u) ? (v & ~(1u << 31)) : ((v & ~1u) | (1u << 31));
                    return true;
                }
            }
            if (off == YogaGpuBringup::kCxMiscTcmRetOff) tcmRet = v;
            return true;
        };
        auto readSmmu = [&](uint32_t off, uint32_t &out, uint64_t &esr) -> bool {
            esr = 0;
            if (mode == 3u && off == 0x0800u) { out = ~0u; esr = 0x96000010ULL; return false; }
            if (off == 0x0000u) out = smmuScr0;
            else if (off == 0x0020u) out = 0x4c017e18u;
            else if (off == 0x0024u) out = 0x40000016u;
            else if (off == 0x0028u) out = 0x00005522u;
            else if (off == 0x0800u) out = smr0;
            else if (off == 0x0800u + 20u) out = smr5;
            else if (off == 0x0c00u) out = s2cr0;
            else if (off == 0x0c00u + 20u) out = s2cr5;
            else if (off == 0x20000u) out = cb0Sctlr;
            else if (off == 0x21000u) out = cb1Sctlr;
            else out = 0u;
            return true;
        };
        auto writeSmmu = [&](uint32_t off, uint32_t v, uint64_t &esr) -> bool {
            esr = 0;
            if (mode == 4u && off == 0x0800u + 20u) { esr = 0x96000050ULL; return false; }
            if (mode == 6u && off == 0x0800u) { esr = 0x96000010ULL; return false; }
            if (off == 0x0000u) smmuScr0 = v;
            else if (off == 0x0800u) smr0 = v;
            else if (off == 0x0800u + 20u) smr5 = v;
            else if (off == 0x0c00u) s2cr0 = v;
            else if (off == 0x0c00u + 20u) s2cr5 = v;
            else if (off == 0x20000u) cb0Sctlr = v;
            else if (off == 0x21000u) cb1Sctlr = v;
            return true;
        };
        auto readGpu = [&](uint32_t dw, uint32_t &out, uint64_t &esr) -> bool {
            esr = 0;
            if (dw == YogaGpuBringup::kGmuFwInitRes) out = fwInit;
            else if (dw == YogaGpuBringup::kGmuHfiStatus) out = hfiStatus;
            else if (dw == YogaGpuBringup::kGmuG2hIrqInfo) out = g2hInfo;
            else if (dw == YogaGpuBringup::kGmuSptpracPwr) out = gxPwr;
            else if (dw == YogaGpuBringup::kRbbmStatus) out = 0x80000000u;
            else if (dw == YogaGpuBringup::kCpRbRptr) out = rbRptr;
            else if (dw == YogaGpuBringup::kCpRbWptr) out = rbWptr;
            else if (dw == YogaGpuBringup::kGmuDtcmStart + 0xff8u) out = dtcmVer;
            else out = 0u;
            return true;
        };
        auto writeGpu = [&](uint32_t dw, uint32_t v, uint64_t &esr) -> bool {
            esr = 0;
            if (dw == YogaGpuBringup::kGmuItcmStart) itcm0 = v;
            else if (dw == YogaGpuBringup::kGmuDtcmStart + 0xff7u) dtcmVer = v;
            else if (dw == YogaGpuBringup::kGmuCm3SysReset) {
                cm3Reset = v;
                if (v == 0u && mode != 2u) fwInit = 0x100u;
            } else if (dw == YogaGpuBringup::kGmuHfiCtrlInit && v == 1u) {
                hfiStatus = 1u;
            } else if (dw == YogaGpuBringup::kGmuG2hIrqClr) {
                g2hInfo &= ~v;
            } else if (dw == YogaGpuBringup::kGmuH2gIntrSet) {
                if (v & 1u) {
                    // Simulate GMU draining cmdq0 and posting ACK on msgq1.
                    uint8_t *hfiVa = arena.gmuMiscVa + 0x8000u;
                    auto *q0r = reinterpret_cast<uint32_t *>(hfiVa + 24u + 40u);
                    auto *q0w = reinterpret_cast<uint32_t *>(hfiVa + 24u + 44u);
                    auto *q1w = reinterpret_cast<uint32_t *>(hfiVa + 24u + 48u + 44u);
                    auto *q0d = reinterpret_cast<uint32_t *>(hfiVa + 4096u);
                    auto *q1d = reinterpret_cast<uint32_t *>(hfiVa + 8192u);
                    const uint32_t hdr = q0d[*q0r];
                    *q0r = *q0w;
                    const uint32_t w = *q1w;
                    q1d[w] = (3u << 8) | 126u;
                    q1d[(w + 1u) % 1024u] = hdr;
                    q1d[(w + 2u) % 1024u] = 0u;
                    *q1w = (w + 4u) % 1024u;
                    g2hInfo |= 1u;
                }
                if (v & (1u << 30)) { gxPwr = 0u; g2hInfo |= (1u << 31); }
                if (v & (1u << 31)) { gxPwr = 3u; }
            } else if (dw == YogaGpuBringup::kCpSqeCntl) {
                sqeCntl = v;
            } else if (dw == YogaGpuBringup::kCpRbWptr) {
                rbWptr = v;
                rbRptr = v;
                if (sqeCntl == 1u) {
                    auto *mp = reinterpret_cast<uint32_t *>(arena.memptrsVa);
                    if (fenceStage == 0u) {
                        mp[4] = 0xdeadbeefu;
                        ++fenceStage;
                    } else {
                        mp[5] = 0x11223344u;
                        auto *px = reinterpret_cast<uint32_t *>(arena.rtVa);
                        px[0] = 0xff2288eeu;
                        px[31u * 64u + 31u] = 0xff2288eeu;
                    }
                }
            }
            return true;
        };
        auto readCmdDb = [&](uint32_t off, uint32_t &out, uint64_t &esr) -> bool {
            esr = 0;
            if (mode == 5u && off == 4u) { out = ~0u; esr = 0x96000010ULL; return false; }
            out = off + 4u <= sizeof(cmdDb) ? YogaGpuBringup::le32(cmdDb + off) : 0u;
            return true;
        };

        YogaGpuBringupReport rep{};
        YogaGpuBringup::run(
            arena, gmuFw, 68u, sqeFw, sizeof(sqeFw),
            readCc, writeCc, readGpu, writeGpu, readSmmu, writeSmmu, readCmdDb,
            [](uint32_t off) -> uint64_t { return 0xa0000000ULL + off; },
            [](const void *, size_t) {}, [](unsigned) {}, rep);

        for (unsigned i = 0; i < 8u; ++i) assert((ccClk[i] & 1u) == 0u);
        assert(smmuScr0 == 0x002d0406u);
        if (mode == 0u) {
            assert(!strcmp(rep.phase, "a2d-ok") && rep.faultCount == 0u);
            assert(rep.clkReadyMask == 0xffu && rep.itcmWords == 2u && rep.dtcmWords == 1u && rep.icacheBytesLoaded == 8u);
            assert(rep.gmuReady && rep.hfiReady && rep.gxOn && rep.sqeFenceOk && rep.a2dOk);
            assert(rep.hfiStepMask == 0x1fu && rep.cmdDbFoundMask == 0xffu);
            assert(rep.sqeFenceGot == 0xdeadbeefu && rep.a2dFenceGot == 0x11223344u && rep.a2dPx0 == 0xff2288eeu);
            assert(rep.smr5Rb == ((1u << 31) | 5u) && rep.smr0Rb == (1u << 31));
            assert(itcm0 == 0x11111111u && tcmRet == 1u && cm3Reset == 1u && sqeCntl == 0u);
            assert(cb1Sctlr == 0u && cb0Sctlr == 0u && smr5 == 0u && smr0 == 0u);
            assert(YogaGpuBringup::le32(arena.sqeVa) == 0x12345678u);
        } else if (mode == 1u) {
            assert(!strcmp(rep.phase, "smmu-guard") && rep.smmuValidSmr == 1u && !rep.gmuReady);
        } else if (mode == 2u) {
            assert(!strcmp(rep.phase, "gmu-fw-timeout") && !rep.gmuReady && cm3Reset == 1u && cb1Sctlr == 0u && smr5 == 0u);
        } else if (mode == 3u) {
            assert(!strcmp(rep.phase, "smmu-audit-fault") && rep.faultCount == 1u && rep.faults[0].region == 2u && rep.faults[0].off == 0x0800u && rep.cmdDbMagic == 0x0c0330dbu);
        } else if (mode == 4u) {
            assert(!strcmp(rep.phase, "smmu-cb1-fault") && rep.faultCount >= 1u && rep.faults[0].region == 2u && rep.faults[0].off == 0x0814u && rep.faults[0].isWrite == 1u && !rep.gmuReady && rep.cmdDbMagic == 0x0c0330dbu);
        } else if (mode == 5u) {
            assert(!strcmp(rep.phase, "cmddb-fault") && rep.faultCount >= 1u && rep.faults[0].region == 4u && rep.gmuReady && rep.hfiReady && !rep.gxOn && cm3Reset == 1u);
        } else {
            assert(!strcmp(rep.phase, "smmu-cb0-fault") && rep.faultCount >= 1u && rep.faults[0].region == 2u && rep.faults[0].off == 0x0800u && rep.gxOn && sqeCntl == 0u && cm3Reset == 1u);
        }
    }

    free(arena.cb1TablesVa); free(arena.gmuMiscVa); free(arena.icacheVa);
    free(arena.cb0TablesVa); free(arena.sqeVa); free(arena.rb0Va);
    free(arena.memptrsVa); free(arena.trapVa); free(arena.rtVa);
}

static void cacheTests() {
    static uint8_t cache[4096 * YogaReadCache::slots], dma[65536], out[65536];
    YogaReadCache c = {};
    c.data = cache;
    auto fetch = [](uint64_t at, unsigned n) {
        assert(n && n <= 16 && at + n <= 164);
        for (unsigned i = 0; i < n; ++i) memset(dma + 4096 * i, at + i, 4096);
        return at != 25;
    };
    for (unsigned i = 100; i < 164; ++i) {
        assert(c.read(i, 1, 164, out, dma, fetch) == 1 && out[4095] == i);
    }
    assert(c.commands == 5 && c.fetched == 64 && c.hits == 59);
    assert(!c.read(164, 1, 164, out, dma, fetch));
    assert(!c.read(25, 1, 164, out, dma, fetch));
    assert(!c.read(25, 1, 164, out, dma, fetch));
    assert(c.read(100, 1, 164, out, dma, fetch) == 1 && out[0] == 100);
    assert(c.read(98, 5, 164, out, dma, fetch) == 5);
    assert(c.fetched == 66 && c.hits == 63 && c.full == 3);
    for (unsigned i = 0; i < 5; ++i) assert(out[i * 4096] == i + 98);
    auto alias = [](uint64_t at, unsigned n) {
        assert(n == 1);
        memset(dma, at / YogaReadCache::sets, 4096);
        return true;
    };
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (unsigned i = 0; i < 4; ++i) {
            assert(c.read(400 + i * YogaReadCache::sets, 1, 5000, out, dma, alias) == 1);
            assert(out[4095] == i);
        }
    }
    assert(c.fetched == 70 && c.hits == 67);
}

static void amuTests() {
    YogaCoreSample a,b;
    YogaAmuTotals ca,cb;
    YogaAmuCluster report;
    a.update(0,100,200);
    report.collect(a,ca);
    assert(!report.sum.intervals && !report.activeMHz() && !report.effectiveMHz());

    // A 100 ms interval at 2700 MHz, then a flat interval. Another core
    // spends half of its 300 ms interval at 1900 MHz. Weight by time.
    a.update(100000,270000100,1920200);
    a.update(200000,270000100,1920200);
    b.update(1,0,0);
    b.update(300001,285000000,2880000);
    report.collect(a,ca);
    report.collect(b,cb);
    assert(report.cores==2 && report.sum.intervals==3 && report.sum.coreUs==500000);
    assert(report.sum.flatUs==100000 && !report.sum.gaps && !report.deferred);
    assert(report.dutyPct()==50 && report.activeMHz()==2220 && report.effectiveMHz()==1110);
    assert(report.maxActiveMHz==2700 && !report.overflow);
    report={};
    report.collect(a,ca);
    report.collect(b,cb);
    assert(!report.cores && !report.sum.intervals && !report.sum.coreUs);

    // A slow sampler and a low-duty core must contribute all AMU counts.
    // Synthetic 9 GHz exercises frequencies wider than the old packed field.
    a.update(20200000,45270000100ULL,97920200);
    ++a.version; // Writer is publishing. Do not block or advance the cursor.
    report.collect(a,ca);
    assert(report.deferred==1 && !report.sum.cycles && ca.cycles==270000000);
    ++a.version;
    report={};
    report.collect(a,ca);
    assert(report.cores==1 && report.sum.intervals==1 && report.sum.coreUs==20000000);
    assert(report.dutyPct()==25 && report.activeMHz()==9000 && report.effectiveMHz()==2250);
    assert(!report.overflow);

    // Rebase discontinuities. Keep valid intervals on both sides, including
    // short reference deltas and an observable skew above 100% duty.
    b.update(300101,285108000,2882160);
    b.update(300201,0,0);       // Counter reset.
    b.update(300301,100,0);     // Only one counter advanced.
    b.update(300200,200,200);   // Clock went backwards.
    b.update(300300,108200,2360);
    report={};
    report.collect(b,cb);
    assert(report.sum.gaps==3 && report.sum.intervals==2 && report.sum.coreUs==200);
    assert(report.dutyPct()==113 && report.activeMHz()==960 && report.effectiveMHz()==1080);
    assert(!report.overflow);
    b.update(300400,108200,2360);
    report={};
    report.collect(b,cb);
    assert(report.sum.flatUs==100 && !report.cores && !report.activeMHz() && !report.dutyPct());

    YogaCoreSample extreme;
    YogaAmuTotals cursor;
    extreme.update(0,0,0);
    extreme.update(1,UINT64_MAX,1);
    report={};
    report.collect(extreme,cursor);
    assert(report.overflow && report.sum.cycles==UINT64_MAX && report.sum.reference==1);
    puts("AMU weighted duty, active/effective MHz, coverage and gaps PASS");
}
int main() {
    using K = YogaKeySession;
    K session{};
    assert(session.request(17,0,0,false,false,false) == K::NotReady);
    assert(session.request(0,0,0,false,false,true) == K::Invalid);
    assert(session.request(0,0,0,false,false,false) == K::Success);
    assert(session.request(14,0,1,false,true,false) == K::System);
    assert(session.request(7,1,1,false,true,false) == K::Invalid);
    assert(session.request(7,1,1,true,true,false) == K::LockState);
    assert(session.request(17,1,0,true,false,true) == K::DeviceState);
    assert(session.request(35,1,0,true,false,true) == K::DeviceState);
    assert(session.request(40,2,1,true,true,false) == K::Generation);
    assert(session.request(10,2,1,true,true,true) == K::Wrap);
    assert(session.request(11,2,0,true,false,true) == K::Unwrap);
    assert(session.request(23,1,0,true,false,true) == K::BagUuid);
    assert(session.request(160,0,0,false,false,false) == K::Success);
    assert(session.request(142,1,0,true,false,false) == K::Unsupported);
    assert(K::kDefaultLockState == 0);
    assert(!K::isPerUserHandle(0, 0) && !K::isPerUserHandle(1, 0) &&
           !K::isPerUserHandle(1, static_cast<uint64_t>(-3)) &&
           !K::isPerUserHandle(1, static_cast<uint64_t>(-6)) &&
           K::isPerUserHandle(1, static_cast<uint64_t>(-501)));
    uint8_t der[192] = {};
    const size_t derLen = K::encodeDeviceState(der, sizeof(der));
    assert(derLen > 20 && derLen < sizeof(der) && der[0] == 0x31);
    assert(K::encodeDeviceState(der, 8) == 0);
    const uint8_t id[] = "YOGA-TEST-UUID-0001";
    uint8_t devKey[32] = {}, uuid1[16] = {}, uuid2[16] = {};
    K::deriveDeviceKey(id, sizeof(id) - 1, devKey);
    K::bagUuid(devKey, uuid1);
    K::bagUuid(devKey, uuid2);
    assert(!memcmp(uuid1, uuid2, sizeof(uuid1)));
    const uint8_t secret[32] = {1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,
                                17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32};
    uint8_t blob[K::kTagBytes + sizeof(secret)] = {}, plain[sizeof(secret)] = {};
    K::wrapKey(devKey, secret, sizeof(secret), blob);
    assert(memcmp(blob + K::kTagBytes, secret, sizeof(secret)) != 0);
    assert(K::unwrapKey(devKey, blob, sizeof(blob), plain) && !memcmp(plain, secret, sizeof(secret)));
    blob[0] ^= 1;
    assert(!K::unwrapKey(devKey, blob, sizeof(blob), plain));
    blob[0] ^= 1;
    blob[K::kTagBytes + 3] ^= 0x80;
    assert(!K::unwrapKey(devKey, blob, sizeof(blob), plain));
    assert(!K::unwrapKey(devKey, blob, K::kTagBytes, plain));
    using WD = YogaWatchdogStatus;
    assert(WD::allowType(0) && WD::allowType(1) && !WD::allowType(2) && !WD::allowType(~0u));
    for (unsigned i = 0; i < 256; ++i) {
        const auto q = WD::query(i, 0, 1, true, false, false, 0, false);
        assert(q == (i == 0 || i == 5 ? WD::Scalar : i == 9 ? WD::BadShape : WD::Unsupported));
    }
    assert(WD::query(9,0,0,false,false,false,2,true) == WD::Pair);
    assert(WD::query(9,0,0,false,false,false,1,true) == WD::BadShape);
    assert(WD::query(9,0,0,false,false,true,2,true) == WD::BadShape);
    assert(WD::query(0,0,1,false,false,false,0,false) == WD::BadShape);
    assert(WD::query(0,1,1,true,false,false,0,false) == WD::BadShape);
    for (unsigned scenario=0; scenario<10; ++scenario) {
        using C = YogaCxVote;
        uint32_t vote = C::baseline;
        if (scenario == 1) vote &= ~1u;
        unsigned writes = 0, delay = 0, reads = 0, clockSamples = 0;
        C test{};
        const char *result = test.run([&]() { return vote; }, [&]() -> uint32_t {
            ++reads;
            if (scenario == 2 && reads == 2) return C::power;
            if (scenario == 3 && writes == 1) return ~0u;
            if (scenario == 4 && reads == 4) return C::physicalOff;
            if (scenario == 5 || writes != 1) return C::physicalOff;
            return C::power | C::physicalOff;
        }, [&](uint32_t v) {
            assert(((v ^ (vote & C::controlMask)) == 1u) && ++writes <= 2);
            if ((scenario == 6 && writes == 1) || (scenario == 7 && writes == 2)) return;
            vote = v;
            if (scenario == 8 && writes == 1) vote |= C::power;
            // Scenario 9 mirrors real #59 X1E hardware RO FSM status bits (0x08 / 0x68).
            if (scenario == 9 && writes == 1) vote |= 0x08000000u;
            if (scenario == 9 && writes == 2) vote |= 0x68000000u;
        }, [&](unsigned us) { delay += us; },
        [&](uint32_t &busClk, uint32_t &gmuClk) {
            ++clockSamples;
            busClk = 0x80000000u;
            gmuClk = 0x00000001u;
        });
        const char *expected[] = {"cx-confirmed","skip-state","skip-changing","bad-status",
                                  "unstable","timeout","vote-rejected","restore-mismatch",
                                  "cx-confirmed","cx-confirmed"};
        assert(!strcmp(result, expected[scenario]) && delay <= 2504);
        if (scenario == 0 || scenario == 8 || scenario == 9)
            assert(clockSamples == 1 && test.busClock == 0x80000000u && test.gmuClock == 1u);
        else if (scenario == 7) assert(clockSamples == 1);
        else assert(clockSamples == 0 && test.busClock == 0 && test.gmuClock == 0);
        if (scenario == 1 || scenario == 2) assert(!writes);
        else if (scenario != 7) assert((vote & C::controlMask) == C::baseline);
        if (scenario == 5) assert(test.polls == C::maxPoll);
    }
    // Stage-3 X1-85 GCC/GPUCC clock enable, SMMU GR0 read gating, and clean restore.
    for (unsigned s3case = 0; s3case < 2; ++s3case) {
        YogaGpuStage3 s3{};
        uint32_t ccAhb = 0x80000000u, ccSmmu = 0x80000000u;
        unsigned smmuReads = 0, smmuPolls = 0;
        s3.run(
            [](uint32_t off) -> uint32_t {
                if (off == 0x004) return 0x80000003u;
                if (off == 0x15c) return 0x80000000u;
                return 0x11000000u | off;
            },
            []() -> uint32_t { return 0x00018000u; },
            [&](uint32_t off) -> uint32_t {
                if (off == 0x911c) return ccAhb;
                if (off == 0x7000) {
                    if (s3case == 0 && (ccSmmu & 1u) && ++smmuPolls >= 2) ccSmmu &= ~(1u << 31);
                    return ccSmmu;
                }
                return 0x22000000u | off;
            },
            [&](uint32_t off, uint32_t val) {
                if (off == 0x911c) ccAhb = val;
                if (off == 0x7000) ccSmmu = val;
            },
            [&](uint32_t off) -> uint32_t {
                ++smmuReads;
                if (off == 0x000) return 0x00000400u;
                if (off == 0x020) return 0x00000004u; // 4 SMRs
                if (off == 0x024) return 0x00000008u; // 8 CBs
                if (off == 0x808) return 0x80000005u; // SMR 2 valid
                if (off == 0xc08) return 0x00010001u; // S2CR 2
                return 0;
            },
            [](unsigned) {});
        assert(s3.gccCfgAhb == 0x80000003u && s3.gccDdrssAxi == 0x80000000u && s3.gccPllVote == 0x00018000u);
        assert(s3.enabledAhb && s3.enabledSmmuClk);
        assert((ccAhb & 1u) == 0 && (ccSmmu & 1u) == 0);
        if (s3case == 0) {
            assert(s3.clocksReady && s3.smmuRead && smmuReads > 0);
            assert(s3.smrValidCount == 1 && s3.smrFirstIdx == 2 && s3.smrFirstVal == 0x80000005u && s3.s2crFirstVal == 0x00010001u);
        } else {
            assert(!s3.clocksReady && !s3.smmuRead && smmuReads == 0);
        }
    }
    YogaAdreno::State state{};
    constexpr uint32_t on = 1u << 31;
    uint32_t regs[] = {0x22f801, 0, 1, 1, on, 0, 0, 0, 1, 0x20c, 3, 3};
    const uint32_t addresses[] = {0x03d99108,0x03d9953c,0x03d9911c,0x03d9913c,
        0x03d9953c,0x03d7e340,0x03d8ec4c,0x03d00840,0x03d02020,0x03d02008,0x03d02018,0x03d0201c};
    unsigned index = 0;
    auto gpuSample = [&]() {
        index = 0;
        return state.sample([&](uint32_t a, uint32_t &v){
            assert(index < 12 && a == addresses[index]); v=regs[index++]; return true;
        });
    };
    assert(!strcmp(gpuSample(), "cx-off") && index==2);
    regs[1]=~0u;
    assert(!strcmp(gpuSample(), "cx-unavailable") && index==2);
    regs[1]=on;
    assert(!strcmp(gpuSample(), "cx-external") && index==2);
    regs[0]=on; regs[2]=on;
    assert(!strcmp(gpuSample(), "clocks-halted") && index==4);
    regs[2]=1; regs[3]=0;
    assert(!strcmp(gpuSample(), "clocks-unvoted") && index==4);
    regs[3]=1; regs[4]=0;
    assert(!strcmp(gpuSample(), "cx-changing") && index==5);
    regs[4]=on; regs[5]=2;
    assert(!strcmp(gpuSample(), "gx-clock-off") && index==6);
    regs[5]=0; regs[6]=1;
    assert(!strcmp(gpuSample(), "ahb-fenced") && index==7);
    regs[6]=0;
    assert(!strcmp(gpuSample(), "ring-idle-unowned") && state.words==8192);
    regs[11]=8192;
    assert(!strcmp(gpuSample(), "bad-pointer"));
    YogaAdreno::Fence f{};
    assert(f.encode(0x400000, 7, 8188, 8192) && f.packet[0]==0x703d8003);
    assert(!f.complete(6,0) && !f.complete(7,8191) && f.complete(7,0));
    assert(!f.encode(1,1,0,8192) && !f.complete(7,0));
    assert(!f.encode(4096,1,8190,8192));
    uint8_t companion[] = {6, 0x30, 15, 0, 0, 0};
    assert(yogaBulkBurst(companion, 6, 4, 1024) == 15);
    assert(!yogaBulkBurst(companion, 5, 4, 1024));
    assert(!yogaBulkBurst(companion, 6, 3, 512));
    companion[2] = 16;
    assert(!yogaBulkBurst(companion, 6, 4, 1024));
    uint32_t addr = 0;
    assert(YogaAdreno::registerAddress(0x03d6a000, 0x34ffc, addr) && addr == 0x03d9effc);
    assert(!YogaAdreno::registerAddress(0x03d6a000, 0x35000, addr));
    assert(!YogaAdreno::registerAddress(0x03d00000, 1, addr));
    assert(!YogaAdreno::registerAddress(0, 0, addr));
    assert(!strcmp(YogaAdreno::probe([](const char *, uint32_t &) { return false; }), "chip-id"));
    cacheTests(); prefetchTests(); journalTests(); setupRecoveryTests(); dataStoreTests(); seededStoreTests(); apfsDataRoleTests(); gpuBringupTests();
    puts("Journal recovery, cache, GPU bringup and governor PASS");
    Seed seed;
    memset(seed.first, 42, 4096);
    Descriptor b;
    YogaDataOverlay d;
    d.slabPages = 1;
    bool oom = false;
    auto io = [&](bool w, uint64_t pos, uint64_t n) {
        return d.transfer(seed, &b, w, pos, n, oom);
    };
    assert(io(false, 0, 8192) == 8192 && b.data[0] == 42 && !b.data[4096] && !allocated);
    memset(b.data, 8, 1024);
    assert(io(true, 3584, 1024) == 1024 && !oom);
    assert(io(false, 0, 8192) == 8192 && seed.first[3584] == 42);
    assert(b.data[3583] == 42 && b.data[3584] == 8 && b.data[4607] == 8 && !b.data[4608]);
    b.available = 17;
    assert(io(true, seed.bytes - 512, 512) == 17);
    assert(io(false, seed.bytes - 512, 512) == 512 && b.data[16] == 42 && !b.data[17]);
    assert(!io(true, seed.bytes - 1, 2) && !io(false, UINT64_MAX, 1));
    budget = 0;
    assert(!io(true, 12288, 512) && oom);
    d.clear();
    assert(!allocated && !d.resident);
    {
        // Default 256-page (1 MiB) IOMallocZeroData slab path across multiple slabs,
        // partial slab cleanup when IOMallocZeroData fails, and 3 GiB default limit.
        YogaDataOverlay slabOverlay;
        assert(slabOverlay.limit == 3072ULL * 1024 * 1024 && slabOverlay.slabPages == 256);
        budget = 1000;
        bool slabOom = false;
        for (unsigned p = 0; p < 600; ++p) {
            memset(b.data, static_cast<int>((p & 0x7fu) + 1u), 4096);
            b.available = 4096;
            assert(slabOverlay.transfer(seed, &b, true, uint64_t(p) * 4096, 4096, slabOom) == 4096 && !slabOom);
        }
        // 1 Branch + 2 Leafs + 600 data pages = 603 resident pages, carved from only 3 data slabs (6 total allocs + 3 SlabNodes = 9 allocs!).
        assert(slabOverlay.resident == 603ULL * 4096 && allocated == 9);
        for (unsigned p : {0u, 255u, 256u, 511u, 512u, 599u}) {
            memset(b.data, 0, 4096);
            assert(slabOverlay.transfer(seed, &b, false, uint64_t(p) * 4096, 4096, slabOom) == 4096);
            assert(b.data[0] == static_cast<uint8_t>((p & 0x7fu) + 1u) && b.data[4095] == b.data[0]);
        }
        // Cap limit right at current resident bytes: next new page must fail cleanly without leaking.
        const uint64_t savedLimit = slabOverlay.limit;
        slabOverlay.limit = slabOverlay.resident;
        assert(!slabOverlay.transfer(seed, &b, true, 600ULL * 4096, 4096, slabOom) && slabOom);
        slabOverlay.limit = savedLimit;
        slabOverlay.clear();
        assert(!allocated && !slabOverlay.resident);

        // SlabNode allocation succeeds (budget=3: Branch, Leaf, SlabNode), then IOMallocZeroData fails: no leak.
        budget = 3;
        slabOom = false;
        assert(!slabOverlay.transfer(seed, &b, true, 0, 4096, slabOom) && slabOom);
        slabOverlay.clear();
        assert(!allocated && !slabOverlay.resident);
    }
    int dc;
    assert(!yogaTemperature(123, dc) && yogaTemperature(0x200000 | 605, dc) && dc == 605);
    assert(yogaTemperature(0x200fff, dc) && dc == -1 && !yogaTemperature(0x2007ff, dc));
    amuTests();
    puts("Data COW and telemetry PASS");
}
