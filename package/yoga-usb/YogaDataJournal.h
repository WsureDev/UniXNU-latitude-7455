// SPDX-License-Identifier: MIT
#pragma once

// Dedicated, contiguous exFAT file. Blocks 0 and 1048575 are immutable anchors.
// A record is committed by its header, after the payload has reached media.
// Never reuse space or quietly reset a damaged or foreign journal.
extern "C" uint64_t xhci_now_us(void);
bool yogaJournalOpen(bool &enabled);
bool yogaJournalIO(bool write, uint32_t block, uint8_t *data, uint32_t count);

void dellDataStatus(unsigned mode, unsigned cursor);

struct YogaDataJournal {
    struct Header {
        uint8_t magic[8];
        uint32_t index, length;
        uint64_t offset;
        uint8_t seed[32], digest[32];
    };
    static_assert(sizeof(Header) == 88, "journal format");
    static constexpr unsigned end = 1048575, chunk = 65536, allocation = chunk + 8192;
    uint8_t *stage = nullptr;
    uint32_t cursor = 1, reads = 0, records = 0, prefetch = 0;
    bool enabled = false, failed = false;

    struct Span {
        uint8_t *p;
        uint64_t readBytes(uint64_t at, void *to, uint64_t n) {
            memcpy(to, p + at, n);
            return n;
        }
        uint64_t writeBytes(uint64_t at, const void *from, uint64_t n) {
            memcpy(p + at, from, n);
            return n;
        }
    };

    void hash(const Header &h, uint8_t out[32]) {
        SHA256_CTX ctx;
        SHA256_Init(&ctx);
        SHA256_Update(&ctx, &h, sizeof(h) - sizeof(h.digest));
        SHA256_Update(&ctx, stage + 4096, h.length);
        SHA256_Final(out, &ctx);
    }

    template<class Seed>
    bool open(Seed &disk, YogaDataOverlay &cow, const uint8_t id[32]) {
        const uint64_t start=xhci_now_us();
        const bool ok=restore(disk,cow,id);
        // Count journal body READs (including the terminator), excluding the two anchors.
        printf("Yoga Data: mode=%s replay_ms=%llu records=%u blocks=%u reads=%u prefetch=%u rc=%s\n",
               enabled || !ok ? "persistent" : "volatile",
               (unsigned long long)((xhci_now_us()-start)/1000),records,cursor-1,reads,prefetch,ok?"0":"err");
        dellDataStatus(ok ? (enabled ? 2u : 1u) : 3u,cursor);
        return ok;
    }

    template<class Seed>
    bool restore(Seed &disk, YogaDataOverlay &cow, const uint8_t id[32]) {
        if (!yogaJournalOpen(enabled)) return false;
        if (!enabled) return true;
        stage = static_cast<uint8_t *>(IOMallocZero(allocation));
        if (!stage) return false;
        // One forward-only cache, freed even on corruption or transport failure.
        struct Window {
            uint8_t *buf = static_cast<uint8_t *>(IOMallocZero(chunk));
            uint32_t base = 0, count = 0;
            ~Window() { if (buf) IOFree(buf, chunk); }
        } cache;
        if (cache.buf) prefetch = chunk / 4096;
        auto readBlocks = [&](uint32_t block, uint8_t *dst, uint32_t count) {
            while (count) {
                if (!prefetch) {
                    ++reads;
                    if (!yogaJournalIO(false,block++,dst,1)) return false;
                    dst += 4096;
                    --count;
                    continue;
                }
                if (block < cache.base || block >= cache.base + cache.count) {
                    cache.base = block;
                    cache.count = end-block < prefetch ? end-block : prefetch;
                    ++reads;
                    // A failed bulk command can still own a pending xHCI TRB.
                    if (!yogaJournalIO(false,block,cache.buf,cache.count)) return false;
                }
                const unsigned offset = block-cache.base;
                const unsigned n = count < cache.count-offset ? count : cache.count-offset;
                memcpy(dst,cache.buf+4096*offset,n*4096);
                dst += n*4096;
                count -= n;
                block += n;
            }
            return true;
        };
        bool oom = false;
        Span bytes{stage + 4096};
        while (cursor < end) {
            if (!readBlocks(cursor, stage, 1)) return false;
            unsigned i = 0;
            while (i < 4096 && !stage[i]) ++i;
            if (i == 4096) break;
            Header h;
            memcpy(&h, stage, sizeof(h));
            if (memcmp(h.magic, "YOGACOW1", 8) || h.index != cursor ||
                memcmp(h.seed, id, 32) || !h.length || h.length > chunk ||
                h.offset >= disk.bytes || h.length > disk.bytes - h.offset ||
                (h.offset | h.length) % 512) return false;
            const unsigned pages = (h.length + 4095) / 4096;
            if (pages >= end - cursor || !readBlocks(cursor + 1, bytes.p, pages)) return false;
            uint8_t digest[32];
            hash(h, digest);
            if (memcmp(digest, h.digest, 32) ||
                cow.transfer(disk, &bytes, true, h.offset, h.length, oom) != h.length) return false;
            ++records;
            cursor += 1 + pages;
        }
        return true;
    }

    // NativeRamBlock::gate serializes both the RAM view and the journal.
    // Poison the disk on any failed write. Never serve uncommitted RAM bytes.
    template<class Seed, class Descriptor>
    uint64_t transfer(Seed &disk, YogaDataOverlay &cow, const uint8_t id[32],
                      Descriptor *buf, bool write, uint64_t pos, uint64_t len, bool &oom) {
        if (failed) return 0;
        if (!enabled || !write) return cow.transfer(disk, buf, write, pos, len, oom);
        failed = true;
        const uint64_t result=append(disk,cow,id,buf,pos,len,oom);
        dellDataStatus(failed ? 3u : 2u,cursor);
        return result;
    }

    template<class Seed, class Descriptor>
    uint64_t append(Seed &disk, YogaDataOverlay &cow, const uint8_t id[32],
                    Descriptor *buf,uint64_t pos,uint64_t len,bool &oom) {
        if (!len || (pos | len) % 512 || pos >= disk.bytes || len > disk.bytes - pos ||
            (len + 4095) / 4096 + (len + chunk - 1) / chunk > end - cursor) return 0;
        if (cow.transfer(disk, buf, true, pos, len, oom) != len) return 0;
        Span bytes{stage + 4096};
        for (uint64_t at = 0; at < len;) {
            Header h = {};
            memcpy(h.magic, "YOGACOW1", 8);
            h.index = cursor;
            h.offset = pos + at;
            h.length = len - at > chunk ? chunk : static_cast<uint32_t>(len - at);
            memcpy(h.seed, id, 32);
            const unsigned pages = (h.length + 4095) / 4096;
            memset(stage, 0, 8192 + pages * 4096);
            if (cow.transfer(disk, &bytes, false, h.offset, h.length, oom) != h.length) return 0;
            // After a crash there may be uncommitted payload beyond the
            // first empty block. Seal its tail before resuming shorter writes.
            // Include the zero tail in the same durable write where possible.
            unsigned batch = pages;
            if (cursor + 1 + pages < end) {
                if (pages < chunk / 4096) ++batch;
                else if (!yogaJournalIO(true, cursor + 1 + pages, stage, 1)) return 0;
            }
            hash(h, h.digest);
            memcpy(stage, &h, sizeof(h));
            if (!yogaJournalIO(true, cursor + 1, bytes.p, batch) ||
                !yogaJournalIO(true, cursor, stage, 1)) return 0;
            cursor += pages + 1;
            at += h.length;
        }
        failed = false;
        return len;
    }

    void clear() {
        if (stage) IOFree(stage, allocation);
        stage = nullptr;
    }
};
