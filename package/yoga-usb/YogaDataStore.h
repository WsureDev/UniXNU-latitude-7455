// SPDX-License-Identifier: MIT
#pragma once

#include "DellStoreLayout.h"

// V1 supports a one-time migration from the read-only YOGACOW1 journal to a
// 16 GiB file. V2 is independently seeded offline and must never import V1
// or the journal. Its usable capacity follows the two verified anchors.
// Both formats update mapped 4 KiB pages in place.
bool yogaStoreOpen(bool &enabled, uint32_t &seededPages);
bool yogaStoreIO(bool write, uint32_t block, uint8_t *data, uint32_t count);
bool yogaStoreSync();
bool yogaRootsReady();

struct YogaDataStore {
    static constexpr uint32_t kPageBytes = DellStoreLayout::kPageBytes;
    static constexpr uint32_t kBatchPages = 16; // 64 KiB, matches YOGA_USB_READ_BYTES
    static constexpr uint32_t kStageBytes = (kBatchPages + 2) * kPageBytes;
    static constexpr uint32_t kEntriesPerDirBlock = DellStoreLayout::kEntriesPerPage;
    static constexpr uint32_t kDirValidBit = DellStoreLayout::kDirValidBit;
    static constexpr uint32_t kMapChunkShift = 18; // 262,144 uint32_t = 1 MiB per 1 GiB virtual span
    static constexpr uint32_t kMapChunkEntries = 1u << kMapChunkShift;
    static constexpr uint32_t kMaxMapChunks = 512; // Up to 512 GiB virtual disk
    static constexpr uint32_t kDirChunkBlocks = 256; // 1 MiB per directory chunk
    // The directory pointer table must cover any contiguous store on this
    // partition. Allocate chunks only for the actual directory at open.
    static constexpr uint32_t kMaxDirChunks =
        (DellStoreLayout::directoryPages((DellStoreLayout::kDataEndLba - DellStoreLayout::kAfterLogLba) /
                                         DellStoreLayout::kSectorsPerPage) +
         kDirChunkBlocks - 1) / kDirChunkBlocks;
    static constexpr uint32_t kCacheWays = 4;
    static constexpr uint32_t kCacheSlabPages = 256; // 1 MiB per cache slab
    static constexpr uint32_t kMaxCacheSlabs = 512;

    static constexpr uint32_t kDefaultTotalBlocks = DellStoreLayout::kStoreV1Blocks;
    static constexpr uint32_t kDefaultDirStart = DellStoreLayout::kDirStart;
    // V1 uses complete directory pages, with one spare page before its tail anchor.
    static constexpr uint32_t kDefaultDirBlocks =
        (kDefaultTotalBlocks - DellStoreLayout::kFixedPages) / (kEntriesPerDirBlock + 1);
    static constexpr uint32_t kDefaultDataStart = kDefaultDirStart + kDefaultDirBlocks;
    static constexpr uint32_t kDefaultMaxSlots = kDefaultDirBlocks * kEntriesPerDirBlock;
    static_assert(kDefaultDirStart + kDefaultDirBlocks == kDefaultDataStart, "directory layout");
    static_assert(kDefaultMaxSlots == kDefaultDirBlocks * kEntriesPerDirBlock, "slot directory alignment");
    static_assert(kDefaultDataStart + kDefaultMaxSlots + 1 == kDefaultTotalBlocks - 1, "16 GiB store layout");

    struct Superblock {
        uint8_t magic[8];
        uint32_t version;
        uint32_t totalBlocks;
        uint32_t dirStart;
        uint32_t dirBlocks;
        uint32_t dataStart;
        uint32_t maxSlots;
        uint32_t importedRecords;
        uint32_t importedBlocks;
        uint32_t initialSlots;
        uint32_t reserved;
        uint8_t seed[32];
        uint32_t crc32;
    };
    static_assert(sizeof(Superblock) == 84, "store superblock format");

    struct CacheSet {
        uint32_t tag[kCacheWays]; // 0 = empty, else vpage + 1
        uint8_t ref[kCacheWays];
        uint8_t hand;
        uint8_t pad[3];
    };
    static_assert(sizeof(CacheSet) == 24, "cache set metadata");

    // Keep pointer tables out of NativeRamBlock's inline IOKit kalloc_type object
    // (XNU enforces sizeof(NativeRamBlock) <= KALLOC_SAFE_ALLOC_SIZE = 16384).
    struct Tables {
        uint32_t *mapChunks[kMaxMapChunks];
        uint32_t mapChunkCount[kMaxMapChunks];
        uint32_t *dirChunks[kMaxDirChunks];
        uint32_t dirChunkBytes[kMaxDirChunks];
        uint8_t *cacheSlabs[kMaxCacheSlabs];
        uint32_t cacheSlabBytes[kMaxCacheSlabs];
    };

    uint32_t totalBlocks = kDefaultTotalBlocks;
    uint32_t dirStart = kDefaultDirStart;
    uint32_t dirBlocks = kDefaultDirBlocks;
    uint32_t dataStart = kDefaultDataStart;
    uint32_t maxSlots = kDefaultMaxSlots;
    uint32_t cacheSets = 16384; // 65,536 x 4 KiB = 256 MiB cache

    Tables *tables = nullptr;
    uint8_t *ioStage = nullptr;
    CacheSet *sets = nullptr;
    uint32_t activeCacheSets = 0;

    uint64_t virtualPages = 0;
    uint64_t resident = 0;
    uint64_t cacheHits = 0;
    uint64_t cacheMisses = 0;
    uint32_t allocatedSlots = 0;
    uint32_t initialSlots = 0;
    uint32_t importedRecords = 0;
    uint32_t importedBlocks = 0;
    uint32_t bootReads = 0;
    bool storeEnabled = false;
    bool seededStore = false;
    bool migratedThisBoot = false;
    bool failed = false;

#if defined(KERNEL) || defined(_IOKIT_IOLIB_H) || defined(__IOKIT_IOLIB_H)
    static void *allocDataBytes(size_t bytes) { return IOMallocZeroData(bytes); }
    static void freeDataBytes(void *ptr, size_t bytes) { IOFreeData(ptr, bytes); }
#else
    static void *allocDataBytes(size_t bytes) { return IOMallocZero(bytes); }
    static void freeDataBytes(void *ptr, size_t bytes) { IOFree(ptr, bytes); }
#endif

    static uint32_t crc32(const uint8_t *data, size_t bytes) {
        uint32_t crc = 0xffffffffu;
        for (size_t i = 0; i < bytes; ++i) {
            crc ^= data[i];
            for (unsigned b = 0; b < 8; ++b)
                crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
        return ~crc;
    }

    static bool isBlankBlock(const uint8_t *block) {
        uint8_t acc = 0;
        for (unsigned i = 0; i < kPageBytes; ++i) acc |= block[i];
        return acc == 0;
    }

    static uint16_t getLe16(const uint8_t *p) {
        return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
    }
    static uint32_t getLe32(const uint8_t *p) {
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }
    static uint64_t getLe64(const uint8_t *p) {
        return static_cast<uint64_t>(getLe32(p)) |
               (static_cast<uint64_t>(getLe32(p + 4)) << 32);
    }
    static void putLe16(uint8_t *p, uint16_t v) {
        p[0] = static_cast<uint8_t>(v);
        p[1] = static_cast<uint8_t>(v >> 8);
    }
    static void putLe32(uint8_t *p, uint32_t v) {
        for (unsigned i = 0; i < 4; ++i)
            p[i] = static_cast<uint8_t>(v >> (i * 8));
    }
    static void putLe64(uint8_t *p, uint64_t v) {
        for (unsigned i = 0; i < 8; ++i)
            p[i] = static_cast<uint8_t>(v >> (i * 8));
    }
    static uint64_t apfsFletcher64(const uint8_t *block) {
        uint64_t sum1 = 0, sum2 = 0;
        for (unsigned off = 8; off < kPageBytes; off += 4) {
            sum1 += getLe32(block + off);
            sum2 += sum1;
        }
        constexpr uint64_t kMod = 0xffffffffULL;
        sum1 %= kMod;
        sum2 %= kMod;
        const uint64_t ck1 = kMod - ((sum1 + sum2) % kMod);
        const uint64_t ck2 = kMod - ((sum1 + ck1) % kMod);
        return (ck2 << 32) | ck1;
    }
    static bool apfsValidObject(const uint8_t *block) {
        return getLe64(block) == apfsFletcher64(block);
    }

    struct PageSpan {
        uint8_t *ptr;
        uint64_t readBytes(uint64_t at, void *dst, uint64_t n) const {
            memcpy(dst, ptr + at, static_cast<size_t>(n));
            return n;
        }
        uint64_t writeBytes(uint64_t at, const void *src, uint64_t n) {
            memcpy(ptr + at, src, static_cast<size_t>(n));
            return n;
        }
    };

    bool durable() const { return storeEnabled; }

    bool validGeometry() const {
        return dirStart == kDefaultDirStart && dirBlocks > 0 && dirBlocks <= kMaxDirChunks * kDirChunkBlocks &&
               maxSlots && maxSlots <= dirBlocks * kEntriesPerDirBlock &&
               dataStart == dirStart + dirBlocks &&
               (seededStore ? (dirBlocks == DellStoreLayout::directoryPages(totalBlocks) &&
                               totalBlocks == dataStart + maxSlots + 1 &&
                               totalBlocks % DellStoreLayout::kPagesPerCluster == 0)
                            : (maxSlots == dirBlocks * kEntriesPerDirBlock &&
                               totalBlocks > dataStart + maxSlots + 1)) &&
               cacheSets <= (kMaxCacheSlabs * kCacheSlabPages) / kCacheWays &&
               (cacheSets == 0 || (cacheSets & (cacheSets - 1)) == 0);
    }

    bool ensureMapChunk(uint64_t vpage) {
        if (!tables || vpage >= virtualPages) return false;
        const uint32_t c = static_cast<uint32_t>(vpage >> kMapChunkShift);
        if (c >= kMaxMapChunks) return false;
        if (tables->mapChunks[c]) return true;
        const uint64_t base = static_cast<uint64_t>(c) << kMapChunkShift;
        const uint64_t rem = virtualPages - base;
        const uint32_t entries = rem < kMapChunkEntries ? static_cast<uint32_t>(rem) : kMapChunkEntries;
        const size_t bytes = static_cast<size_t>(entries) * sizeof(uint32_t);
        auto *mem = static_cast<uint32_t *>(allocDataBytes(bytes));
        if (!mem) return false;
        tables->mapChunks[c] = mem;
        tables->mapChunkCount[c] = entries;
        resident += bytes;
        return true;
    }

    uint32_t getMap(uint64_t vpage) const {
        if (!tables || vpage >= virtualPages) return 0;
        const uint32_t c = static_cast<uint32_t>(vpage >> kMapChunkShift);
        const uint32_t off = static_cast<uint32_t>(vpage & (kMapChunkEntries - 1));
        if (c >= kMaxMapChunks || !tables->mapChunks[c] || off >= tables->mapChunkCount[c]) return 0;
        return tables->mapChunks[c][off];
    }

    bool setMap(uint64_t vpage, uint32_t slot) {
        if (!ensureMapChunk(vpage)) return false;
        const uint32_t c = static_cast<uint32_t>(vpage >> kMapChunkShift);
        const uint32_t off = static_cast<uint32_t>(vpage & (kMapChunkEntries - 1));
        tables->mapChunks[c][off] = slot;
        return true;
    }

    uint8_t *dirBlockPtr(uint32_t d) const {
        return reinterpret_cast<uint8_t *>(tables->dirChunks[d / kDirChunkBlocks]) +
               static_cast<size_t>(d % kDirChunkBlocks) * kPageBytes;
    }

    uint32_t getDir(uint32_t idx) const {
        const uint32_t d = idx / kEntriesPerDirBlock;
        const uint32_t off = idx % kEntriesPerDirBlock;
        const auto *blk = reinterpret_cast<const uint32_t *>(dirBlockPtr(d));
        return blk[off];
    }

    void setDir(uint32_t idx, uint32_t val) {
        const uint32_t d = idx / kEntriesPerDirBlock;
        const uint32_t off = idx % kEntriesPerDirBlock;
        auto *blk = reinterpret_cast<uint32_t *>(dirBlockPtr(d));
        blk[off] = val;
    }

    bool allocMetadata(uint64_t diskBytes) {
        if (!diskBytes || (diskBytes % kPageBytes) || diskBytes > (1ULL << 39) || !validGeometry())
            return false;
        virtualPages = diskBytes / kPageBytes;
        if (virtualPages > 0x7fffffffULL) return false;
        tables = static_cast<Tables *>(IOMallocZero(sizeof(Tables)));
        if (!tables) return false;
        resident += sizeof(Tables);
        ioStage = static_cast<uint8_t *>(allocDataBytes(kStageBytes));
        if (!ioStage) return false;
        resident += kStageBytes;
        const uint32_t nDirChunks = (dirBlocks + kDirChunkBlocks - 1) / kDirChunkBlocks;
        for (uint32_t c = 0; c < nDirChunks; ++c) {
            const uint32_t rem = dirBlocks - c * kDirChunkBlocks;
            const uint32_t blocks = rem < kDirChunkBlocks ? rem : kDirChunkBlocks;
            const uint32_t bytes = blocks * kPageBytes;
            tables->dirChunks[c] = static_cast<uint32_t *>(allocDataBytes(bytes));
            if (!tables->dirChunks[c]) return false;
            tables->dirChunkBytes[c] = bytes;
            resident += bytes;
        }
        return true;
    }

    void initCache() {
        if (!cacheSets || !tables) return;
        const size_t metaBytes = static_cast<size_t>(cacheSets) * sizeof(CacheSet);
        sets = static_cast<CacheSet *>(allocDataBytes(metaBytes));
        if (!sets) return;
        resident += metaBytes;
        const uint32_t totalFrames = cacheSets * kCacheWays;
        const uint32_t nSlabs = (totalFrames + kCacheSlabPages - 1) / kCacheSlabPages;
        for (uint32_t s = 0; s < nSlabs; ++s) {
            const uint32_t rem = totalFrames - s * kCacheSlabPages;
            const uint32_t pages = rem < kCacheSlabPages ? rem : kCacheSlabPages;
            const uint32_t bytes = pages * kPageBytes;
            tables->cacheSlabs[s] = static_cast<uint8_t *>(allocDataBytes(bytes));
            if (!tables->cacheSlabs[s]) {
                freeCache();
                return;
            }
            tables->cacheSlabBytes[s] = bytes;
            resident += bytes;
        }
        activeCacheSets = cacheSets;
    }

    void freeCache() {
        if (tables) {
            for (uint32_t s = 0; s < kMaxCacheSlabs; ++s) {
                if (!tables->cacheSlabs[s]) continue;
                freeDataBytes(tables->cacheSlabs[s], tables->cacheSlabBytes[s]);
                resident -= tables->cacheSlabBytes[s];
                tables->cacheSlabs[s] = nullptr;
                tables->cacheSlabBytes[s] = 0;
            }
        }
        if (sets) {
            const size_t metaBytes = static_cast<size_t>(cacheSets) * sizeof(CacheSet);
            freeDataBytes(sets, metaBytes);
            resident -= metaBytes;
            sets = nullptr;
        }
        activeCacheSets = 0;
    }

    uint8_t *cacheFramePtr(uint32_t setIdx, uint32_t way) const {
        const uint32_t frame = setIdx * kCacheWays + way;
        return tables->cacheSlabs[frame / kCacheSlabPages] +
               static_cast<size_t>(frame % kCacheSlabPages) * kPageBytes;
    }

    uint32_t cacheSetIndex(uint32_t vpage) const {
        return ((vpage ^ (vpage >> 13)) * 2654435761u) & (activeCacheSets - 1u);
    }

    const uint8_t *cacheLookup(uint32_t vpage) {
        if (!activeCacheSets) return nullptr;
        const uint32_t s = cacheSetIndex(vpage);
        const uint32_t want = vpage + 1u;
        CacheSet &cs = sets[s];
        for (uint32_t w = 0; w < kCacheWays; ++w) {
            if (cs.tag[w] == want) {
                cs.ref[w] = 1;
                ++cacheHits;
                return cacheFramePtr(s, w);
            }
        }
        ++cacheMisses;
        return nullptr;
    }

    void cacheStore(uint32_t vpage, const uint8_t *pageData) {
        if (!activeCacheSets) return;
        const uint32_t s = cacheSetIndex(vpage);
        const uint32_t want = vpage + 1u;
        CacheSet &cs = sets[s];
        for (uint32_t w = 0; w < kCacheWays; ++w) {
            if (cs.tag[w] == want) {
                memcpy(cacheFramePtr(s, w), pageData, kPageBytes);
                cs.ref[w] = 1;
                return;
            }
        }
        for (uint32_t w = 0; w < kCacheWays; ++w) {
            if (!cs.tag[w]) {
                cs.tag[w] = want;
                cs.ref[w] = 1;
                memcpy(cacheFramePtr(s, w), pageData, kPageBytes);
                return;
            }
        }
        for (;;) {
            const uint32_t w = cs.hand & (kCacheWays - 1u);
            cs.hand = static_cast<uint8_t>((w + 1u) & (kCacheWays - 1u));
            if (cs.ref[w]) {
                cs.ref[w] = 0;
            } else {
                cs.tag[w] = want;
                cs.ref[w] = 1;
                memcpy(cacheFramePtr(s, w), pageData, kPageBytes);
                return;
            }
        }
    }

    bool rwDirectoryRange(bool write, uint32_t firstDirBlock, uint32_t count) {
        uint32_t done = 0;
        while (done < count) {
            const uint32_t cur = firstDirBlock + done;
            const uint32_t inChunk = kDirChunkBlocks - (cur % kDirChunkBlocks);
            uint32_t n = count - done;
            if (n > kBatchPages) n = kBatchPages;
            if (n > inChunk) n = inChunk;
            if (!write) ++bootReads;
            if (!yogaStoreIO(write, dirStart + cur, dirBlockPtr(cur), n)) return false;
            done += n;
        }
        return true;
    }

    template<class Seed>
    bool migrateFromJournal(Seed &disk, YogaDataOverlay &cow, YogaDataJournal &legacy,
                            const uint8_t seedId[32], uint8_t *scratch) {
        if (!legacy.restore(disk, cow, seedId) || !legacy.enabled) {
            legacy.clear();
            return false;
        }
        importedRecords = legacy.records;
        importedBlocks = legacy.cursor - 1u;
        bootReads += legacy.reads;
        legacy.clear();

        uint32_t batchFirstSlot = 0;
        uint32_t batchCount = 0;
        for (uint32_t bIdx = 0; bIdx < 512; ++bIdx) {
            YogaDataOverlay::Branch *branch = cow.root[bIdx];
            if (!branch) continue;
            for (uint32_t lIdx = 0; lIdx < 512; ++lIdx) {
                YogaDataOverlay::Leaf *leaf = branch->leaf[lIdx];
                if (!leaf) continue;
                for (uint32_t pIdx = 0; pIdx < 512; ++pIdx) {
                    const uint8_t *page = leaf->page[pIdx];
                    if (!page) continue;
                    const uint64_t vpage = (static_cast<uint64_t>(bIdx) << 18) |
                                           (static_cast<uint64_t>(lIdx) << 9) | pIdx;
                    if (vpage >= virtualPages || allocatedSlots >= maxSlots) return false;
                    const uint32_t slot = ++allocatedSlots;
                    if (!setMap(vpage, slot)) return false;
                    setDir(slot - 1u, kDirValidBit | static_cast<uint32_t>(vpage));
                    if (!batchCount) batchFirstSlot = slot;
                    memcpy(ioStage + static_cast<size_t>(batchCount) * kPageBytes, page, kPageBytes);
                    ++batchCount;
                    if (batchCount == kBatchPages) {
                        if (!yogaStoreIO(true, dataStart + batchFirstSlot - 1u, ioStage, batchCount))
                            return false;
                        batchCount = 0;
                    }
                }
            }
        }
        if (batchCount && !yogaStoreIO(true, dataStart + batchFirstSlot - 1u, ioStage, batchCount))
            return false;
        if (!yogaStoreSync()) return false;
        if (!rwDirectoryRange(true, 0, dirBlocks) || !yogaStoreSync()) return false;

        initialSlots = allocatedSlots;
        Superblock sb = {};
        memcpy(sb.magic, "YOGASUP1", 8);
        sb.version = 1;
        sb.totalBlocks = totalBlocks;
        sb.dirStart = dirStart;
        sb.dirBlocks = dirBlocks;
        sb.dataStart = dataStart;
        sb.maxSlots = maxSlots;
        sb.importedRecords = importedRecords;
        sb.importedBlocks = importedBlocks;
        sb.initialSlots = initialSlots;
        sb.reserved = 0;
        memcpy(sb.seed, seedId, 32);
        sb.crc32 = crc32(reinterpret_cast<const uint8_t *>(&sb), sizeof(Superblock) - sizeof(uint32_t));
        memset(scratch, 0, kPageBytes);
        memcpy(scratch, &sb, sizeof(sb));
        if (!yogaStoreIO(true, 1, scratch, 1) || !yogaStoreSync()) return false;

        cow.clear();
        migratedThisBoot = true;
        return true;
    }

    bool resumeExisting(const uint8_t seedId[32], const uint8_t *scratch) {
        bool legacyEnabled = false;
        if (!yogaJournalOpen(legacyEnabled) || !legacyEnabled) return false;
        for (unsigned i = sizeof(Superblock); i < kPageBytes; ++i)
            if (scratch[i]) return false;
        Superblock sb = {};
        memcpy(&sb, scratch, sizeof(sb));
        const uint32_t expectedCrc = crc32(scratch, sizeof(Superblock) - sizeof(uint32_t));
        if (memcmp(sb.magic, seededStore ? "YOGASUP2" : "YOGASUP1", sizeof(sb.magic)) ||
            sb.version != (seededStore ? 2u : 1u) || sb.reserved != 0 ||
            (seededStore && (sb.importedRecords || sb.importedBlocks || !sb.initialSlots)) ||
            sb.crc32 != expectedCrc || memcmp(sb.seed, seedId, 32) ||
            sb.totalBlocks != totalBlocks || sb.dirStart != dirStart ||
            sb.dirBlocks != dirBlocks || sb.dataStart != dataStart ||
            sb.maxSlots != maxSlots || sb.initialSlots > maxSlots) return false;

        importedRecords = sb.importedRecords;
        importedBlocks = sb.importedBlocks;
        initialSlots = sb.initialSlots;
        if (!rwDirectoryRange(false, 0, dirBlocks)) return false;
        // V2 has a partial final directory page. Nonzero padding would name
        // storage beyond the last valid slot, possibly the immutable anchor.
        for (uint32_t i = maxSlots; i < dirBlocks * kEntriesPerDirBlock; ++i)
            if (getDir(i)) return false;

        uint32_t firstZero = maxSlots;
        for (uint32_t idx = 0; idx < maxSlots; ++idx) {
            const uint32_t e = getDir(idx);
            if (!e) {
                firstZero = idx;
                break;
            }
            if (!(e & kDirValidBit)) return false;
            const uint64_t vpage = e & ~kDirValidBit;
            if (vpage >= virtualPages || getMap(vpage) != 0) return false;
            if (!setMap(vpage, idx + 1u)) return false;
            allocatedSlots = idx + 1u;
        }
        if (allocatedSlots < initialSlots) return false;

        if (firstZero < maxSlots) {
            const uint32_t tornBlock = firstZero / kEntriesPerDirBlock;
            bool dirtyBlock0 = false, dirtyBlock1 = false;
            for (uint32_t idx = firstZero + 1u; idx < maxSlots; ++idx) {
                const uint32_t e = getDir(idx);
                if (!e) continue;
                const uint32_t blk = idx / kEntriesPerDirBlock;
                if (blk > tornBlock + 1u || !(e & kDirValidBit)) return false;
                const uint64_t vpage = e & ~kDirValidBit;
                if (vpage >= virtualPages || getMap(vpage) != 0) return false;
                setDir(idx, 0);
                if (blk == tornBlock) dirtyBlock0 = true;
                else dirtyBlock1 = true;
            }
            if (dirtyBlock0 && !rwDirectoryRange(true, tornBlock, 1)) return false;
            if (dirtyBlock1 && !rwDirectoryRange(true, tornBlock + 1u, 1)) return false;
            if ((dirtyBlock0 || dirtyBlock1) && !yogaStoreSync()) return false;
        }
        return true;
    }

    template<class Seed>
    bool open(Seed &disk, YogaDataOverlay &cow, YogaDataJournal &legacy, const uint8_t seedId[32]) {
        storeEnabled = false;
        migratedThisBoot = false;
        failed = false;
        allocatedSlots = initialSlots = importedRecords = importedBlocks = bootReads = 0;
        uint32_t seededPages = 0;
        if (!yogaStoreOpen(storeEnabled, seededPages)) {
            printf("Yoga Data: mode=persistent replay_ms=0 records=0 blocks=0 reads=0 prefetch=0 rc=err\n");
            dellDataStatus(3u, 1u);
            return false;
        }
        if (!storeEnabled) {
            if (!legacy.open(disk, cow, seedId)) return false;
            if (!ensureApfsDataRole(disk, cow, legacy, seedId)) {
                failed = true;
                dellDataStatus(3u, legacy.cursor);
                return false;
            }
            return true;
        }

        seededStore = seededPages != 0;
        if (seededStore) {
            totalBlocks = seededPages;
            dirStart = kDefaultDirStart;
            dirBlocks = DellStoreLayout::directoryPages(totalBlocks);
            dataStart = dirStart + dirBlocks;
            maxSlots = totalBlocks - dataStart - 1u;
            printf("Yoga Store: seeded v2 pages=%u dir=%u slots=%u\n", totalBlocks, dirBlocks, maxSlots);
        }
        const uint64_t start = xhci_now_us();
        bool ok = allocMetadata(disk.bytes);
        uint8_t *scratch = ok ? (ioStage + static_cast<size_t>(kBatchPages) * kPageBytes) : nullptr;
        if (ok) {
            ++bootReads;
            ok = yogaStoreIO(false, 1, scratch, 1);
        }
        if (ok) {
            if (isBlankBlock(scratch))
                ok = !seededStore && migrateFromJournal(disk, cow, legacy, seedId, scratch);
            else ok = resumeExisting(seedId, scratch);
        }
        if (ok) {
            initCache();
            ok = ensureApfsDataRole(disk, cow, legacy, seedId);
        } else {
            cow.clear();
        }

        const unsigned long long elapsedMs = static_cast<unsigned long long>((xhci_now_us() - start) / 1000);
        const uint32_t repRecords = migratedThisBoot ? importedRecords : allocatedSlots;
        const uint32_t repBlocks = migratedThisBoot ? importedBlocks : allocatedSlots;
        printf("Yoga Store: state=%s slots=%u/%u migrated_records=%u migrated_blocks=%u cache_sets=%u ms=%llu\n",
               !ok ? "failed" : (migratedThisBoot ? "migrated" : "resumed"),
               allocatedSlots, maxSlots, importedRecords, importedBlocks, activeCacheSets, elapsedMs);
        printf("Yoga Data: mode=persistent replay_ms=%llu records=%u blocks=%u reads=%u prefetch=%u rc=%s\n",
               elapsedMs, repRecords, repBlocks, bootReads, 16u, ok ? "0" : "err");
        dellDataStatus(ok ? 4u : 3u, allocatedSlots + 1u);
        if (!ok) failed = true;
        return ok;
    }

    template<class Seed, class Descriptor>
    uint64_t readStore(Seed &disk, Descriptor *buf, uint64_t pos, uint64_t len) {
        static const uint8_t zero[kPageBytes] = {};
        if (pos >= disk.bytes || len > disk.bytes - pos) return 0;
        uint64_t done = 0;
        while (done < len) {
            const uint64_t cur = pos + done;
            const uint64_t vpage = cur / kPageBytes;
            const unsigned skip = static_cast<unsigned>(cur % kPageBytes);
            uint64_t n = kPageBytes - skip;
            if (n > len - done) n = len - done;

            const uint32_t slot = getMap(vpage);
            if (!slot) {
                const uint8_t *base = disk.find(vpage);
                const uint64_t got = buf->writeBytes(done, (base ? base : zero) + skip, n);
                if (got != n) return done + (got < n ? got : 0);
                done += got;
                continue;
            }
            if (const uint8_t *cached = cacheLookup(static_cast<uint32_t>(vpage))) {
                const uint64_t got = buf->writeBytes(done, cached + skip, n);
                if (got != n) return done + (got < n ? got : 0);
                done += got;
                continue;
            }

            uint32_t run = 1;
            const uint64_t lastVpage = (pos + len - 1u) / kPageBytes;
            while (run < kBatchPages && vpage + run <= lastVpage &&
                   getMap(vpage + run) == slot + run) {
                ++run;
            }
            if (!yogaStoreIO(false, dataStart + slot - 1u, ioStage, run)) {
                failed = true;
                dellDataStatus(3u, allocatedSlots + 1u);
                return 0;
            }
            for (uint32_t k = 0; k < run; ++k) {
                const uint8_t *src = ioStage + static_cast<size_t>(k) * kPageBytes;
                cacheStore(static_cast<uint32_t>(vpage + k), src);
                const uint64_t slicePos = pos + done;
                const unsigned sliceSkip = static_cast<unsigned>(slicePos % kPageBytes);
                uint64_t sliceLen = kPageBytes - sliceSkip;
                if (sliceLen > len - done) sliceLen = len - done;
                const uint64_t got = buf->writeBytes(done, src + sliceSkip, sliceLen);
                if (got != sliceLen) return done + (got < sliceLen ? got : 0);
                done += got;
            }
        }
        return done;
    }

    template<class Seed, class Descriptor>
    uint64_t writeStore(Seed &disk, Descriptor *buf, uint64_t pos, uint64_t len, bool &oom) {
        if (!len || ((pos | len) % 512) || pos >= disk.bytes || len > disk.bytes - pos)
            return 0;
        const uint64_t firstVpage = pos / kPageBytes;
        const uint64_t lastVpage = (pos + len - 1u) / kPageBytes;
        uint64_t neededNew = 0;
        for (uint64_t vp = firstVpage; vp <= lastVpage; ++vp) {
            if (!getMap(vp)) {
                if (!ensureMapChunk(vp)) {
                    oom = true;
                    return 0;
                }
                ++neededNew;
            }
        }
        if (neededNew > maxSlots - allocatedSlots) return 0;

        uint8_t *mergeBuf = ioStage + static_cast<size_t>(kBatchPages + 1u) * kPageBytes;
        uint32_t nextSlot = allocatedSlots;
        uint64_t done = 0;
        uint32_t batchSlots[kBatchPages] = {};
        uint32_t batchVpages[kBatchPages] = {};

        while (done < len) {
            uint32_t batchCount = 0;
            uint64_t batchBytes = 0;
            while (batchCount < kBatchPages && done + batchBytes < len) {
                const uint64_t cur = pos + done + batchBytes;
                const uint64_t vp = cur / kPageBytes;
                const unsigned skip = static_cast<unsigned>(cur % kPageBytes);
                uint64_t n = kPageBytes - skip;
                if (n > len - (done + batchBytes)) n = len - (done + batchBytes);

                uint8_t *dst = ioStage + static_cast<size_t>(batchCount) * kPageBytes;
                const uint32_t existing = getMap(vp);
                if (skip != 0 || n < kPageBytes) {
                    if (existing) {
                        if (const uint8_t *cached = cacheLookup(static_cast<uint32_t>(vp))) {
                            memcpy(dst, cached, kPageBytes);
                        } else {
                            if (!yogaStoreIO(false, dataStart + existing - 1u, mergeBuf, 1))
                                return 0;
                            memcpy(dst, mergeBuf, kPageBytes);
                        }
                    } else if (const uint8_t *base = disk.find(vp)) {
                        memcpy(dst, base, kPageBytes);
                    } else {
                        memset(dst, 0, kPageBytes);
                    }
                }
                if (buf->readBytes(done + batchBytes, dst + skip, n) != n) return 0;

                uint32_t targetSlot = existing;
                if (!targetSlot) {
                    targetSlot = ++nextSlot;
                    setDir(targetSlot - 1u, kDirValidBit | static_cast<uint32_t>(vp));
                    if (!setMap(vp, targetSlot)) {
                        oom = true;
                        return 0;
                    }
                }
                batchSlots[batchCount] = targetSlot;
                batchVpages[batchCount] = static_cast<uint32_t>(vp);
                ++batchCount;
                batchBytes += n;
            }

            uint32_t r = 0;
            while (r < batchCount) {
                uint32_t runLen = 1;
                while (r + runLen < batchCount &&
                       batchSlots[r + runLen] == batchSlots[r] + runLen) {
                    ++runLen;
                }
                if (!yogaStoreIO(true, dataStart + batchSlots[r] - 1u,
                                 ioStage + static_cast<size_t>(r) * kPageBytes, runLen))
                    return 0;
                r += runLen;
            }
            for (uint32_t k = 0; k < batchCount; ++k) {
                cacheStore(batchVpages[k], ioStage + static_cast<size_t>(k) * kPageBytes);
            }
            done += batchBytes;
        }

        if (!yogaStoreSync()) return 0;
        if (nextSlot > allocatedSlots) {
            const uint32_t firstDir = allocatedSlots / kEntriesPerDirBlock;
            const uint32_t lastDir = (nextSlot - 1u) / kEntriesPerDirBlock;
            if (!rwDirectoryRange(true, firstDir, lastDir - firstDir + 1u) || !yogaStoreSync())
                return 0;
            allocatedSlots = nextSlot;
        }
        failed = false;
        return len;
    }

    // Split-container Stage 1 mounts Macintosh HD and Data from two separate APFS containers
    // without an APFS volume group. Setting on-disk apfs_superblock_t.apfs_role to 0x0040 causes
    // Sandbox.kext (_syscall_enable_root_translation / _hook_mount_notify_mount) to disable root
    // path translation and hangs launchd's synchronous cache-tag BootCacheControl task before GUI.
    // Keep on-disk Data APSB apfs_role == 0x0000 (idempotently clearing 0x0040 -> 0x0000 with a
    // valid Fletcher-64 checksum before IOKit publishes media), while XNU publishes Role="Data"
    // and RoleValue=0x0040 in IORegistry after early boot for ADMSystem / StorageKit.
    template<class Seed>
    bool ensureApfsDataRole(Seed &disk, YogaDataOverlay &cow, YogaDataJournal &legacy,
                            const uint8_t seedId[32]) {
        const uint8_t *seed0 = disk.find(0);
        if (!seed0 || memcmp(seed0 + 32, "NXSB", 4) != 0)
            return true;

        const uint64_t totalVirtualBlocks = disk.bytes / kPageBytes;
        if (!totalVirtualBlocks) return true;

        constexpr size_t kWorkBytes = 4u * kPageBytes;
        uint8_t *work = static_cast<uint8_t *>(allocDataBytes(kWorkBytes));
        if (!work) return false;
        struct WorkGuard {
            uint8_t *ptr;
            size_t bytes;
            ~WorkGuard() {
                if (ptr) YogaDataStore::freeDataBytes(ptr, bytes);
            }
        } guard{work, kWorkBytes};

        uint8_t *ephem = work;
        uint8_t *bestNxsb = work + kPageBytes;
        uint8_t *cand = work + 2u * kPageBytes;
        uint8_t *node = work + 3u * kPageBytes;

        bool ioFault = false;
        auto readPage = [&](uint64_t pblk, uint8_t *dst) -> bool {
            if (pblk >= totalVirtualBlocks) return false;
            PageSpan span{dst};
            bool oom = false;
            const uint64_t got = transfer(disk, cow, legacy, seedId, &span, false,
                                          pblk * kPageBytes, kPageBytes, oom);
            if (got != kPageBytes || failed || oom) {
                ioFault = true;
                return false;
            }
            return true;
        };
        auto writePage = [&](uint64_t pblk, uint8_t *src) -> bool {
            if (pblk >= totalVirtualBlocks) return false;
            PageSpan span{src};
            bool oom = false;
            const uint64_t got = transfer(disk, cow, legacy, seedId, &span, true,
                                          pblk * kPageBytes, kPageBytes, oom);
            if (got != kPageBytes || failed || oom) {
                ioFault = true;
                return false;
            }
            return true;
        };

        if (!readPage(0, bestNxsb)) return !ioFault;
        if (memcmp(bestNxsb + 32, "NXSB", 4) != 0 || getLe32(bestNxsb + 36) != kPageBytes ||
            !apfsValidObject(bestNxsb))
            return true;

        uint64_t bestXid = getLe64(bestNxsb + 16);
        const uint32_t rawDescBlocks = getLe32(bestNxsb + 104);
        const uint64_t descBase = getLe64(bestNxsb + 112);
        if ((rawDescBlocks & 0x80000000u) == 0) {
            const uint32_t descBlocks = rawDescBlocks & 0x7fffffffu;
            if (descBlocks > 0 && descBlocks <= 2048u &&
                descBase <= totalVirtualBlocks && descBlocks <= totalVirtualBlocks - descBase) {
                for (uint32_t i = 0; i < descBlocks; ++i) {
                    if (!readPage(descBase + i, cand)) {
                        if (ioFault) return false;
                        continue;
                    }
                    if (memcmp(cand + 32, "NXSB", 4) != 0 || getLe32(cand + 36) != kPageBytes ||
                        !apfsValidObject(cand))
                        continue;
                    const uint64_t cxid = getLe64(cand + 16);
                    if (cxid < bestXid) continue;
                    const uint32_t cRawBlocks = getLe32(cand + 104);
                    const uint32_t cBlocks = cRawBlocks & 0x7fffffffu;
                    const uint64_t cBase = getLe64(cand + 112);
                    const uint32_t cIdx = getLe32(cand + 136);
                    const uint32_t cLen = getLe32(cand + 140);
                    if ((cRawBlocks & 0x80000000u) != 0 || cBlocks != descBlocks ||
                        cBase != descBase || cLen < 1u || cLen > cBlocks || cIdx >= cBlocks ||
                        ((cIdx + cLen - 1u) % cBlocks) != i)
                        continue;

                    bool mapsValid = true;
                    for (uint32_t k = 0; k + 1u < cLen; ++k) {
                        const uint64_t mapBlk = cBase + ((cIdx + k) % cBlocks);
                        if (!readPage(mapBlk, node)) {
                            if (ioFault) return false;
                            mapsValid = false;
                            break;
                        }
                        if (!apfsValidObject(node) || getLe64(node + 16) != cxid ||
                            (getLe32(node + 24) & 0xffffu) != 0x000cu) {
                            mapsValid = false;
                            break;
                        }
                        const uint32_t cpmCount = getLe32(node + 36);
                        if (cpmCount > (kPageBytes - 40u) / 40u) {
                            mapsValid = false;
                            break;
                        }
                        for (uint32_t m = 0; m < cpmCount; ++m) {
                            const uint64_t epPaddr = getLe64(node + 40u + m * 40u + 32u);
                            if (!readPage(epPaddr, ephem)) {
                                if (ioFault) return false;
                                mapsValid = false;
                                break;
                            }
                            if (!apfsValidObject(ephem) || getLe64(ephem + 16) != cxid) {
                                mapsValid = false;
                                break;
                            }
                        }
                        if (!mapsValid) break;
                    }
                    if (mapsValid) {
                        memcpy(bestNxsb, cand, kPageBytes);
                        bestXid = cxid;
                    }
                }
            }
        }

        const uint64_t omapOid = getLe64(bestNxsb + 160);
        if (!omapOid || !readPage(omapOid, node)) return !ioFault;
        if (!apfsValidObject(node) || (getLe32(node + 24) & 0xffffu) != 0x000bu)
            return true;
        const uint64_t omapTreeRoot = getLe64(node + 48);
        if (!omapTreeRoot) return true;

        auto lookupOmap = [&](uint64_t targetOid, uint64_t maxXid, uint64_t &outPaddr) -> bool {
            uint64_t cur = omapTreeRoot;
            for (unsigned depth = 0; depth < 8u; ++depth) {
                if (!readPage(cur, node)) return false;
                if (!apfsValidObject(node)) return false;
                const uint16_t t = static_cast<uint16_t>(getLe32(node + 24) & 0xffffu);
                if (t != 0x0002u && t != 0x0003u) return false;
                const uint16_t btnFlags = getLe16(node + 32);
                const uint32_t btnNkeys = getLe32(node + 36);
                const uint16_t tocOff = getLe16(node + 40);
                const uint16_t tocLen = getLe16(node + 42);
                const uint32_t tocStart = 56u + tocOff;
                const uint32_t valEnd = kPageBytes - ((btnFlags & 0x0001u) ? 40u : 0u);
                if (tocStart > valEnd || tocLen > valEnd - tocStart) return false;
                const uint32_t keyStart = tocStart + tocLen;
                const bool isLeaf = (btnFlags & 0x0002u) != 0;
                const bool isFixed = (btnFlags & 0x0004u) != 0;
                const uint32_t entrySize = isFixed ? 4u : 8u;
                if (btnNkeys > tocLen / entrySize) return false;
                const uint32_t valNeed = isLeaf ? 16u : 8u;

                bool haveBest = false;
                uint64_t bestKeyOid = 0;
                uint32_t bestValPos = 0;
                for (uint32_t i = 0; i < btnNkeys; ++i) {
                    const uint8_t *te = node + tocStart + i * entrySize;
                    uint16_t kOff = 0, vOff = 0;
                    if (isFixed) {
                        kOff = getLe16(te);
                        vOff = getLe16(te + 2);
                    } else {
                        kOff = getLe16(te);
                        const uint16_t kLen = getLe16(te + 2);
                        vOff = getLe16(te + 4);
                        const uint16_t vLen = getLe16(te + 6);
                        if (kLen < 16u || vLen < valNeed) return false;
                    }
                    if (kOff == 0xffffu || vOff == 0xffffu) continue;
                    const uint32_t kPos = keyStart + kOff;
                    if (kPos + 16u > valEnd || vOff > valEnd - keyStart) return false;
                    const uint32_t vPos = valEnd - vOff;
                    if (vPos < keyStart || vPos + valNeed > valEnd) return false;

                    const uint64_t kOid = getLe64(node + kPos);
                    const uint64_t kXid = getLe64(node + kPos + 8);
                    if (kOid < targetOid || (kOid == targetOid && kXid <= maxXid)) {
                        haveBest = true;
                        bestKeyOid = kOid;
                        bestValPos = vPos;
                    } else {
                        break;
                    }
                }
                if (!haveBest) return false;
                if (isLeaf) {
                    if (bestKeyOid != targetOid) return false;
                    const uint32_t ovFlags = getLe32(node + bestValPos);
                    if (ovFlags & 0x00000001u) return false;
                    outPaddr = getLe64(node + bestValPos + 8);
                    return outPaddr != 0;
                }
                cur = getLe64(node + bestValPos);
                if (!cur) return false;
            }
            return false;
        };

        uint32_t maxFs = getLe32(bestNxsb + 180);
        if (!maxFs || maxFs > 100u) maxFs = 100u;
        if (maxFs > 8u) maxFs = 8u;
        for (uint32_t idx = 0; idx < maxFs; ++idx) {
            const uint64_t fsOid = getLe64(bestNxsb + 184u + idx * 8u);
            if (!fsOid) continue;
            uint64_t apsbPaddr = 0;
            if (!lookupOmap(fsOid, bestXid, apsbPaddr)) {
                if (ioFault) return false;
                continue;
            }
            if (!readPage(apsbPaddr, cand)) {
                if (ioFault) return false;
                continue;
            }
            if (memcmp(cand + 32, "APSB", 4) != 0 ||
                (getLe32(cand + 24) & 0xffffu) != 0x000du ||
                !apfsValidObject(cand))
                continue;
            if (memcmp(cand + 704, "Data\0", 5) != 0)
                continue;
            const uint16_t role = getLe16(cand + 964);
            if (role == 0x0040u) {
                putLe16(cand + 964, 0x0000u);
                putLe64(cand, apfsFletcher64(cand));
                if (!writePage(apsbPaddr, cand)) return false;
                printf("Yoga Data: cleared split-container APFS Data volume role 0x0040 -> 0x0000 at pblk=%llu xid=%llu\n",
                       static_cast<unsigned long long>(apsbPaddr),
                       static_cast<unsigned long long>(bestXid));
            }
            break;
        }
        return !ioFault;
    }

    template<class Seed, class Descriptor>
    uint64_t transfer(Seed &disk, YogaDataOverlay &cow, YogaDataJournal &legacy,
                      const uint8_t seedId[32], Descriptor *buf, bool write,
                      uint64_t pos, uint64_t len, bool &oom) {
        if (failed) return 0;
        if (!storeEnabled) return legacy.transfer(disk, cow, seedId, buf, write, pos, len, oom);
        if (!write) return readStore(disk, buf, pos, len);
        failed = true;
        const uint64_t result = writeStore(disk, buf, pos, len, oom);
        dellDataStatus(failed ? 3u : 4u, allocatedSlots + 1u);
        return result;
    }

    void clear() {
        freeCache();
        if (tables) {
            for (uint32_t c = 0; c < kMaxDirChunks; ++c) {
                if (!tables->dirChunks[c]) continue;
                freeDataBytes(tables->dirChunks[c], tables->dirChunkBytes[c]);
                resident -= tables->dirChunkBytes[c];
                tables->dirChunks[c] = nullptr;
                tables->dirChunkBytes[c] = 0;
            }
            for (uint32_t c = 0; c < kMaxMapChunks; ++c) {
                if (!tables->mapChunks[c]) continue;
                const size_t bytes = static_cast<size_t>(tables->mapChunkCount[c]) * sizeof(uint32_t);
                freeDataBytes(tables->mapChunks[c], bytes);
                resident -= bytes;
                tables->mapChunks[c] = nullptr;
                tables->mapChunkCount[c] = 0;
            }
            IOFree(tables, sizeof(Tables));
            resident -= sizeof(Tables);
            tables = nullptr;
        }
        if (ioStage) {
            freeDataBytes(ioStage, kStageBytes);
            resident -= kStageBytes;
            ioStage = nullptr;
        }
        virtualPages = 0;
        allocatedSlots = initialSlots = importedRecords = importedBlocks = bootReads = 0;
        cacheHits = cacheMisses = 0;
        if (seededStore) {
            totalBlocks = kDefaultTotalBlocks;
            dirStart = kDefaultDirStart;
            dirBlocks = kDefaultDirBlocks;
            dataStart = kDefaultDataStart;
            maxSlots = kDefaultMaxSlots;
            seededStore = false;
        }
        storeEnabled = migratedThisBoot = failed = false;
    }
};
static_assert(sizeof(YogaDataStore) <= 128, "keep NativeRamBlock well below KALLOC_SAFE_ALLOC_SIZE");
