// SPDX-License-Identifier: MIT
#pragma once

// Serialized by NativeRamBlock::gate. Three 9-bit indices cover up to 512 GiB.
// Pointer tables stay in the default pointer heap while 4 KiB COW data pages
// are carved from 1 MiB IOMallocZeroData slabs (kmem_data_private_range, outside
// zalloc zone_map so >1.8 GiB Data overlays never exhaust kalloc.type.var4.4096).
struct YogaDataOverlay {
    static constexpr uint64_t pageSize = 4096;
    // Back the 4 GiB persistent Data journal on Yoga (~7.05 GiB RAM in XNU,
    // 3669 MiB kmem_data_private_range).
    uint64_t limit = 3072ULL * 1024 * 1024;
    struct Leaf { uint8_t *page[512]; };
    struct Branch { Leaf *leaf[512]; };
    struct SlabNode {
        SlabNode *next;
        uint8_t *data;
        uint32_t bytes;
        uint32_t usedPages;
        uint32_t totalPages;
    };
    Branch *root[512] = {};
    SlabNode *slabs = nullptr;
    uint64_t resident = 0;
    uint32_t slabPages = 256;
    bool reported = false;

    template<class T> bool ensure(T *&ptr) {
        static_assert(sizeof(T) == pageSize, "expected one memory page");
        if (ptr) return true;
        if (resident + pageSize > limit) return false;
        ptr = static_cast<T *>(IOMallocZero(pageSize));
        if (!ptr) return false;
        resident += pageSize;
        return true;
    }

#if defined(KERNEL) || defined(_IOKIT_IOLIB_H) || defined(__IOKIT_IOLIB_H)
    static void *allocSlabBytes(size_t bytes) { return IOMallocZeroData(bytes); }
    static void freeSlabBytes(void *ptr, size_t bytes) { IOFreeData(ptr, bytes); }
#else
    static void *allocSlabBytes(size_t bytes) { return IOMallocZero(bytes); }
    static void freeSlabBytes(void *ptr, size_t bytes) { IOFree(ptr, bytes); }
#endif

    uint8_t *allocDataPage() {
        if (resident + pageSize > limit) return nullptr;
        if (!slabs || slabs->usedPages >= slabs->totalPages) {
            const uint64_t remPages = (limit - resident) / pageSize;
            if (!remPages) return nullptr;
            uint32_t want = slabPages ? slabPages : 1u;
            if (want > remPages) want = static_cast<uint32_t>(remPages);
            auto *node = static_cast<SlabNode *>(IOMallocZero(sizeof(SlabNode)));
            if (!node) return nullptr;
            uint8_t *mem = static_cast<uint8_t *>(
                allocSlabBytes(static_cast<size_t>(want) * pageSize));
            if (!mem && want > 64u) {
                want = 64u;
                mem = static_cast<uint8_t *>(
                    allocSlabBytes(static_cast<size_t>(want) * pageSize));
            }
            if (!mem) {
                IOFree(node, sizeof(SlabNode));
                return nullptr;
            }
            node->next = slabs;
            node->data = mem;
            node->bytes = want * static_cast<uint32_t>(pageSize);
            node->usedPages = 0;
            node->totalPages = want;
            slabs = node;
        }
        uint8_t *page = slabs->data + static_cast<size_t>(slabs->usedPages++) * pageSize;
        resident += pageSize;
        return page;
    }

    template<class Seed, class Descriptor>
    uint64_t transfer(Seed &seed, Descriptor *buffer, bool write, uint64_t offset,
                      uint64_t length, bool &noMemory) {
        static const uint8_t zero[pageSize] = {};
        if (offset >= seed.bytes || length > seed.bytes - offset ||
            seed.bytes > (1ULL << 39)) return 0;
        uint64_t done = 0;
        while (done < length) {
            const uint64_t pos = offset + done, index = pos / pageSize;
            const unsigned skip = pos % pageSize;
            uint64_t n = pageSize - skip;
            if (n > length - done) n = length - done;
            Branch *&branch = root[index >> 18];
            const unsigned mid = (index >> 9) & 511, last = index & 511;
            if (write && (!ensure(branch) || !ensure(branch->leaf[mid]))) {
                noMemory = true;
                break;
            }
            Leaf *leaf = branch ? branch->leaf[mid] : nullptr;
            uint8_t *page = leaf ? leaf->page[last] : nullptr;
            const uint8_t *base = page ? page : seed.find(index);
            if (write && !page) {
                page = allocDataPage();
                if (!page) {
                    noMemory = true;
                    break;
                }
                if (base) memcpy(page, base, pageSize);
                leaf->page[last] = page;
            }
            const uint64_t got = write ? buffer->readBytes(done, page + skip, n)
                                       : buffer->writeBytes(done, (base ? base : zero) + skip, n);
            if (got > n) break;
            done += got;
            if (got != n) break;
        }
        return done;
    }

    void clear() {
        for (auto &branch : root) {
            if (!branch) continue;
            for (auto leaf : branch->leaf) {
                if (!leaf) continue;
                IOFree(leaf, pageSize);
            }
            IOFree(branch, pageSize);
            branch = nullptr;
        }
        while (slabs) {
            SlabNode *next = slabs->next;
            freeSlabBytes(slabs->data, slabs->bytes);
            IOFree(slabs, sizeof(SlabNode));
            slabs = next;
        }
        resident = 0;
        reported = false;
    }
};
