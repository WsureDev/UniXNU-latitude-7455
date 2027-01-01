// SPDX-License-Identifier: MIT
#pragma once
#include <stdint.h>

// One source for the Windows provisioner and the USB transport. Preserve the
// decimal declarations below. These are disk identities and format fields,
// never a time budget or a quota. All LBAs are absolute; ends are exclusive.
namespace DellStoreLayout {
// Direct 152d:0583 device, GPT Data partition and exFAT cluster heap as
// measured on the 7455. Changing the disk requires re-verifying the layout.
constexpr uint32_t kSectorBytes = 512;
constexpr uint32_t kPageBytes = 4096;
constexpr uint32_t kSectorsPerCluster = 256;
constexpr uint32_t kHeapLba = 4233216;
constexpr uint32_t kDataEndLba = 120829952;
constexpr uint32_t kMediaSectors = 120831998;
constexpr uint32_t kRootBeginLba = 4235008;
constexpr uint32_t kRootEndLba = 38348544;
constexpr uint32_t kLogLba = 38348800;
constexpr uint32_t kLogBlocks = 1027;
// The c93e778 installer verified these two extents and their paired anchors
// on this enclosure. Never allocate or write a seeded V2 file across either.
constexpr uint32_t kJournalLba = 38357760;
constexpr uint32_t kJournalBlocks = 1048576;
constexpr uint32_t kStoreV1Cluster = 262144;
constexpr uint32_t kStoreV1Blocks = 4194304;
// Each directory word contains a valid bit and a zero-based virtual page.
// Block 0 and the final block hold anchors. Block 1 is the superblock.
constexpr uint32_t kDirStart = 2;
constexpr uint32_t kDirValidBit = 2147483648;
constexpr uint32_t kSectorsPerPage = kPageBytes / kSectorBytes;
constexpr uint32_t kPagesPerCluster = kSectorsPerCluster / kSectorsPerPage;
constexpr uint32_t kEntriesPerPage = kPageBytes / sizeof(uint32_t);
constexpr uint32_t kFixedPages = kDirStart + 1;
constexpr uint32_t kAfterLogLba = ((kLogLba + kLogBlocks * kSectorsPerPage +
    kSectorsPerCluster - 1) / kSectorsPerCluster) * kSectorsPerCluster;
constexpr uint32_t kAfterJournalLba = kJournalLba + kJournalBlocks * kSectorsPerPage;
constexpr uint32_t kStoreV1Lba = kHeapLba + kStoreV1Cluster * kSectorsPerCluster;
constexpr uint32_t kAfterV1Lba = kStoreV1Lba + kStoreV1Blocks * kSectorsPerPage;
// Include a sentinel digit and the trailing NUL for PE_parse_boot_arg_str.
// A longer number cannot be a cluster in this heap and must not be truncated
// into a different, potentially writable extent.
constexpr unsigned decimalDigits(uint32_t n) {
    return n < 10 ? 1 : 1 + decimalDigits(n / 10);
}
constexpr unsigned kClusterArgBytes =
    decimalDigits((kDataEndLba - kHeapLba - 1) / kSectorsPerCluster) + 2;
static_assert(kPageBytes % kSectorBytes == 0 && kSectorsPerCluster % kSectorsPerPage == 0,
              "cluster must consist of complete store pages");
static_assert(kAfterLogLba <= kJournalLba && kAfterJournalLba <= kStoreV1Lba &&
              kAfterV1Lba <= kDataEndLba && kDataEndLba <= kMediaSectors,
              "inconsistent protected USB extents");

// Each V2 directory page describes up to kEntriesPerPage data pages. Use the
// smallest directory that can represent every remaining page in the extent,
// including a partially filled last directory page.
constexpr uint32_t directoryPages(uint32_t pages) {
    return pages > kFixedPages
        ? static_cast<uint32_t>((uint64_t(pages) - kFixedPages + kEntriesPerPage) /
                                (kEntriesPerPage + 1))
        : 0;
}

constexpr bool validV2Extent(uint64_t lba, uint32_t pages) {
    return lba >= kAfterJournalLba && lba < kDataEndLba &&
           (lba - kHeapLba) % kSectorsPerCluster == 0 &&
           pages > kFixedPages + directoryPages(pages) && pages % kPagesPerCluster == 0 &&
           uint64_t(pages) * kSectorsPerPage <=
               (lba < kStoreV1Lba ? kStoreV1Lba : kDataEndLba) - lba &&
           (lba < kStoreV1Lba || lba >= kAfterV1Lba);
}
} // namespace DellStoreLayout
