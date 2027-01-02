#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run with python3 tests/test-thena-lowmem.py /path/to/patched/xnu.

Compile the allocator from the supplied XNU tree against synthetic page records.
No kernel headers, private firmware, device mappings or physical memory are used.
"""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest


def through_function(text, start, name):
    """XNU definitions put the closing function brace in column zero."""
    offset = text.index(start)
    return text[offset:text.index("\n}", text.index("\n" + name + "(", offset)) + 2] + "\n"


def source(root):
    vm = (root / "osfmk/vm/vm_resident.c").read_text()
    kmem = (root / "osfmk/vm/vm_kern.c").read_text()
    io = (root / "iokit/Kernel/IOLib.cpp").read_text()
    # Keep the original yield threshold, reset macro, cursors, helpers, both
    # collection passes, retry logic and cpm_allocate's validation/zeroing.
    cpm = through_function(vm, "#define MAX_CONSIDERED_BEFORE_YIELD", "cpm_allocate")
    for name in ("thena_outside_run", "thena_cpm_page", "vm_page_find_contiguous"):
        if name + "(" not in cpm:
            raise ValueError(f"missing {name} in the supplied allocator")
    threshold, body = cpm.split("\n", 1)
    check = through_function(vm, "static int\nvm_page_verify_contiguous(", "vm_page_verify_contiguous")
    eligible = through_function(vm, "boolean_t\nvm_page_is_relocatable(", "vm_page_is_relocatable")
    dispatch = io.index("adjustedSize = size;", io.index("\nIOKernelAllocateWithPhysicalRestrict("))
    # Simulate a failed virtual address allocation after cpm_allocate succeeds.
    error = kmem.index("\nout_error:", kmem.index("\nkmem_alloc_guard_internal("))
    cleanup = kmem.index("\n\tif (alloc_pages", error)
    return "\n".join((
        threshold, MOCK, check, eligible, body,
        IO_DISPATCH, io[dispatch:io.index("if (KERN_SUCCESS == kr)", dispatch)], "return kr; }",
        RELEASE, kmem[cleanup:kmem.index("\n#if DEBUG", cleanup)], "}", CASES,
    ))


MOCK = r"""
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define assert(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #c); exit(EXIT_FAILURE); } } while (0)
#define panic(...) assert(false)
#define MACRO_BEGIN do {
#define MACRO_END } while (0)
#define __mockable
#define __arm64__ 1
#define XNU_VM_HAS_LINEAR_PAGES_ARRAY 1
#define PAGE_SHIFT 12u /* Latitude XNU uses 4 KiB pages. */
#define PAGE_SIZE (1u << PAGE_SHIFT)
#define atop(addr) ((addr) >> PAGE_SHIFT)
#define atop_64 atop
#define ptoa(pn) ((uint64_t)(pn) << PAGE_SHIFT)
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define MAX(a,b) ((a) > (b) ? (a) : (b))
#define VM_PAGE_NULL NULL
#define VM_OBJECT_NULL NULL
#define VM_PAGE_GET_PHYS_PAGE(m) ((m)->pn)
#define VM_PAGE_OBJECT(m) ((m)->vmp_object)
#define VM_PAGE_WIRED(m) ((m)->vmp_q_state == VM_PAGE_IS_WIRED)
#define NEXT_PAGE(m) ((m)->vmp_snext)
#define VM_PAGE_CHECK(m) assert((m)->canonical)
#define VM_PAGE_ZERO_PAGEQ_ENTRY(m) ((m)->vmp_snext = NULL)
#define VM_CHECK_MEMORYSTATUS ((void)0)
#define vm_page_list_foreach(m,list) for ((m) = (list).vmpl_head; (m); (m) = NEXT_PAGE(m))
#define vm_page_is_canonical(m) ((m)->canonical)
#define vm_page_assign_special_state(m,s) assert((m)->taken && queues && !free_lock)
#define vm_object_lock_try(o) (assert_unused_relocation(), false)
#define vm_object_unlock(o) assert(false)
#define vm_page_relocate(...) (assert_unused_relocation(), KERN_NO_SPACE)
#define vm_page_free_min 0
#define vm_pageout_running TRUE
#define thread_wakeup(e) assert(false)
enum { FALSE, TRUE };
enum { KERN_SUCCESS, KERN_NO_SPACE, KERN_INVALID_ARGUMENT };
enum { KMA_LOMEM = 1, KMA_ZERO = 2 };
enum { ZONE_GC_TRIM, ZONE_GC_DRAIN };
enum { VM_PAGE_NOT_ON_Q, VM_PAGE_ON_FREE_Q, VM_PAGE_ON_FREE_LOCAL_Q, VM_PAGE_ON_PAGEOUT_Q,
       VM_PAGE_USED_BY_COMPRESSOR, VM_PAGE_IS_WIRED, VM_PAGE_ON_ACTIVE_Q };
enum { VM_PAGE_GRAB_OPTIONS_NONE, VM_RELOCATE_REASON_CONTIGUOUS };
typedef int boolean_t, kern_return_t, vm_grab_options_t, vm_relocate_reason_t, kma_flags_t;
typedef uint64_t pmap_paddr_t, vm_object_offset_t, vm_size_t, vm_offset_t, mach_vm_address_t;
typedef uint32_t ppnum_t;
typedef void *vm_object_t;
typedef struct page {
    struct page *vmp_snext;
    vm_object_t vmp_object;
    ppnum_t pn;
    vm_object_offset_t vmp_offset;
    unsigned vmp_q_state, vmp_wire_count;
    bool vmp_pmapped, vmp_dirty, vmp_precious, vmp_lopage, vmp_busy, vmp_wanted, vmp_laundry;
    bool vmp_cleaning, vmp_tabled, vmp_overwriting, vmp_free_when_done, vmp_gobbled;
    bool adopted, present, canonical, taken, zeroed;
} *vm_page_t;
typedef struct { vm_page_t vmpl_head; unsigned vmpl_count; } vm_page_list_t;

/* One ath12k SBL segment (DellWifiMemory.h), plus room to cross the
 * allocator's own pause threshold and retry on a fresh segment. */
enum { SEG = (512 * 1024) / PAGE_SIZE, DMA_LAST = atop(UINT32_MAX),
       LOW_COUNT = MAX_CONSIDERED_BEFORE_YIELD + 2 * SEG,
       LOW_FIRST = DMA_LAST + 1 - LOW_COUNT, HIGH_FIRST = DMA_LAST + 1 + SEG };
static const ppnum_t pmap_first_pnum = LOW_FIRST, vm_pages_first_pnum = HIGH_FIRST;
static const unsigned vm_pages_count = SEG;
static struct page low[LOW_COUNT], high[SEG];
struct range { ppnum_t first, end; };
static const struct range *ranges;
static unsigned vm_page_free_count, vm_page_free_reserved, vm_page_wire_count, vm_page_gobble_count;
static unsigned taken, zeroed, pauses, collections;
static bool queues, free_lock, replacement;
static void (*on_pause)(void), (*on_collect)(void);
static void (*consider_buffer_cache_collect)(int);
static void assert_unused_relocation(void) { assert(false); }
static void c_page_replacement_allowed_start(void) { assert(!replacement); replacement = true; }
static void c_page_replacement_allowed_end(void) { assert(replacement); replacement = false; }
static void vm_page_lock_queues(void) { assert(!queues && !free_lock); queues = true; }
static void vm_free_page_lock(void) { assert(queues && !free_lock); free_lock = true; }
static void vm_free_page_unlock(void) { assert(queues && free_lock); free_lock = false; }
static void vm_page_unlock_queues(void) { assert(queues && !free_lock); queues = false; }
static void unlocked(void) { assert(!queues && !free_lock && !replacement); }
static void mutex_pause(int unused) { unlocked(); (void)unused; ++pauses; if (on_pause) on_pause(); }
static void zone_gc(int action) {
    unlocked();
    assert(action == (collections ? ZONE_GC_DRAIN : ZONE_GC_TRIM));
    ++collections;
    if (on_collect) on_collect();
}
static bool arm_vm_outside_range(unsigned i, pmap_paddr_t *base, pmap_paddr_t *end) {
    if (!ranges[i].end) return false;
    *base = ptoa(ranges[i].first);
    *end = ptoa(ranges[i].end);
    return true;
}
static vm_page_t vm_page_get(unsigned i) {
    assert(queues && i < vm_pages_count);
    return &high[i];
}
static bool pmap_valid_page(ppnum_t pn) {
    assert(queues && free_lock && pn >= LOW_FIRST && pn <= DMA_LAST);
    return low[pn - LOW_FIRST].adopted;
}
static vm_page_t vm_page_find_canonical(ppnum_t pn) {
    assert(queues && pn >= LOW_FIRST && pn <= DMA_LAST);
    vm_page_t m = &low[pn - LOW_FIRST];
    assert(free_lock || m->taken);
    return m->present ? m : NULL;
}
static void vm_page_free_queue_steal(vm_grab_options_t opts, vm_page_t m) {
    assert(opts == VM_PAGE_GRAB_OPTIONS_NONE);
    assert(replacement && queues && free_lock && vm_page_free_count > vm_page_free_reserved);
    assert(m && m->adopted && m->canonical && m->present && !m->taken && !m->vmp_object);
    assert(m->vmp_q_state == VM_PAGE_ON_FREE_Q && m->vmp_busy && !m->vmp_lopage);
    m->taken = true;
    m->vmp_q_state = VM_PAGE_NOT_ON_Q;
    --vm_page_free_count;
    ++taken;
}
static void vm_page_list_push(vm_page_list_t *list, vm_page_t m) {
    assert(queues && !free_lock && m->taken && !NEXT_PAGE(m));
    NEXT_PAGE(m) = list->vmpl_head;
    list->vmpl_head = m;
    ++list->vmpl_count;
}
static void pmap_zero_page(ppnum_t pn) {
    unlocked();
    assert((pn >= LOW_FIRST && pn <= DMA_LAST) || (pn >= HIGH_FIRST && pn < HIGH_FIRST + SEG));
    vm_page_t m = pn >= HIGH_FIRST ? &high[pn - HIGH_FIRST] : &low[pn - LOW_FIRST];
    assert(m->taken && !m->zeroed && (m->vmp_gobbled || VM_PAGE_WIRED(m)));
    m->zeroed = true;
    ++zeroed;
}
static vm_page_t _vm_page_list_pop(vm_page_t *head) {
    vm_page_t m = *head;
    if (m) { *head = NEXT_PAGE(m); NEXT_PAGE(m) = NULL; }
    return m;
}
#define _vm_page_list_foreach_consume(m,head) while (((m) = _vm_page_list_pop(head)))
static void vm_page_free_unlocked(vm_page_t m) {
    unlocked();
    assert(m->taken && !NEXT_PAGE(m) && m->vmp_gobbled && vm_page_gobble_count && vm_page_wire_count);
    m->vmp_gobbled = m->taken = m->zeroed = false;
    m->vmp_q_state = VM_PAGE_ON_FREE_Q;
    --vm_page_gobble_count;
    --vm_page_wire_count;
    ++vm_page_free_count;
}
/* None of the test allocations has guard pages or permits relocation. */
static void vm_page_free_list(vm_page_t list, bool prepare) { assert(!list && !prepare); }
"""


IO_DISPATCH = r"""
static ppnum_t io_limit, io_mask;
enum { NO_CALL, CONTIG, ORDINARY };
static int allocation;
#define kmem_alloc_contig(map,addr,len,mask,maxpn,pmask,opt,tag) \
    (allocation = CONTIG, io_limit = (maxpn), io_mask = (pmask), KERN_SUCCESS)
#define kernel_memory_allocate(...) (allocation = ORDINARY, KERN_SUCCESS)
static int dispatch(vm_size_t size, mach_vm_address_t maxPhys, vm_size_t alignment, bool contiguous) {
    const vm_size_t page_size = PAGE_SIZE, alignMask = alignment - 1;
    const mach_vm_address_t gPhysBase = ptoa(HIGH_FIRST), gPhysSize = ptoa(SEG);
    const ppnum_t gIOLastPage = HIGH_FIRST + SEG - 1;
    vm_size_t adjustedSize;
    int kr, options = KMA_ZERO;
    allocation = NO_CALL;
"""


RELEASE = r"""
static void fail_map(vm_page_t wired_page_list) {
    bool alloc_pages = true;
    vm_page_t guard_left = NULL, guard_stack = NULL, guard_right = NULL;
"""


CASES = r"""
static void reserve_free_pages(void) { vm_page_free_reserved = vm_page_free_count; }
/* Another consumer moves the first candidate to its local queue while
 * the global locks are dropped. The next full run starts one page later. */
static void take_candidate(void) { low[MAX_CONSIDERED_BEFORE_YIELD + 1].vmp_q_state = VM_PAGE_ON_FREE_LOCAL_Q; }
static void collect_page(void) { low[0].vmp_q_state = VM_PAGE_ON_FREE_Q; }
static void init_page(vm_page_t m, ppnum_t pn) {
    *m = (struct page){ .pn = pn, .vmp_offset = (vm_object_offset_t)-1, .vmp_busy = true,
        .vmp_q_state = VM_PAGE_ON_FREE_Q, .canonical = true, .adopted = true, .present = true };
}
static void run(unsigned n, ppnum_t limit, ppnum_t mask, bool wire, int flags, ppnum_t expected) {
    vm_page_t pages = NULL;
    const unsigned before = vm_page_free_count;
    const unsigned normal = vm_page_find_contiguous_last_idx, lomem = vm_page_lomem_find_contiguous_last_idx;
    taken = zeroed = pauses = collections = 0;
    int kr = cpm_allocate(ptoa(n), &pages, limit, mask, wire, flags | KMA_ZERO);
    unlocked();
    if (limit && limit < HIGH_FIRST) {
        assert(normal == vm_page_find_contiguous_last_idx && lomem == vm_page_lomem_find_contiguous_last_idx);
    }
    unsigned got = expected ? n : 0;
    assert(kr == (expected ? KERN_SUCCESS : KERN_NO_SPACE));
    assert(taken == got && zeroed == got && vm_page_free_count == before - got);
    assert(vm_page_wire_count == got && vm_page_gobble_count == (wire ? 0 : got));
    vm_page_t m = pages;
    for (unsigned i = 0; i < got; ++i, m = NEXT_PAGE(m)) {
        assert(m && m->pn == expected + i && m->taken && m->zeroed && m->vmp_gobbled == !wire);
        assert(m->vmp_wire_count == (unsigned)wire && VM_PAGE_WIRED(m) == wire);
    }
    assert(m == NULL);
    if (!wire) {
        fail_map(pages);
        assert(vm_page_free_count == before && !vm_page_wire_count && !vm_page_gobble_count);
    }
}
int main(int argc, char **argv) {
    assert(argc == 2);
    const char *name = argv[1];
    for (unsigned i = 0; i < LOW_COUNT; ++i) init_page(&low[i], LOW_FIRST + i);
    for (unsigned i = 0; i < SEG; ++i) init_page(&high[i], HIGH_FIRST + i);
    vm_page_free_count = LOW_COUNT + SEG;
    vm_page_find_contiguous_last_idx = 1;
    vm_page_lomem_find_contiguous_last_idx = 2;
    /* Half-open loader ranges end at a sentinel. */
    ranges = (struct range[]){{LOW_FIRST, DMA_LAST + 1}, {0}};
    if (!strcmp(name, "io")) {
        assert(dispatch(PAGE_SIZE, UINT32_MAX, PAGE_SIZE, true) == KERN_SUCCESS);
        assert(allocation == CONTIG && io_limit == DMA_LAST && !io_mask);
        run(1, io_limit, io_mask, false, 0, LOW_FIRST);
        assert(dispatch(PAGE_SIZE, UINT32_MAX - 1, PAGE_SIZE, true) == KERN_SUCCESS);
        assert(allocation == CONTIG && io_limit == DMA_LAST - 1);
        /* PPN zero denotes an unrestricted allocation. Reject an interval
         * containing only that page before converting to a PPN. */
        assert(dispatch(PAGE_SIZE, PAGE_SIZE, PAGE_SIZE, true) == 0 && allocation == NO_CALL);
        assert(dispatch(ptoa(SEG), UINT32_MAX, ptoa(SEG), true) == KERN_SUCCESS);
        assert(allocation == CONTIG && io_limit == DMA_LAST && io_mask == SEG - 1);
        assert(dispatch(PAGE_SIZE, 0, PAGE_SIZE, true) == KERN_SUCCESS && allocation == ORDINARY);
        assert(dispatch(ptoa(SEG), UINT32_MAX, PAGE_SIZE, false) == KERN_SUCCESS && allocation == ORDINARY);
    } else if (!strcmp(name, "endpoint")) {
        const ppnum_t aligned = DMA_LAST + 1 - SEG;
        ranges = (struct range[]){{aligned - 1, DMA_LAST + 1}, {0}};
        run(SEG, DMA_LAST - 1, SEG - 1, false, 0, 0);
        run(SEG, DMA_LAST, SEG - 1, false, 0, aligned);
        run(SEG, DMA_LAST, SEG - 1, false, KMA_LOMEM, aligned);
    } else if (!strcmp(name, "boundaries")) {
        ranges = (struct range[]){{LOW_FIRST + SEG + 1, DMA_LAST + 1}, {LOW_FIRST - 1, LOW_FIRST + SEG - 1}, {0}};
        run(SEG, LOW_FIRST + SEG, 0, false, 0, 0);
        run(1, LOW_FIRST, 0, false, 0, LOW_FIRST);
        run(1, LOW_FIRST - 1, 0, false, 0, 0);
    } else if (!strcmp(name, "split")) {
        const ppnum_t mid = LOW_FIRST + SEG / 2;
        ranges = (struct range[]){{LOW_FIRST, mid}, {mid + 1, LOW_FIRST + SEG + 1}, {0}};
        run(SEG, DMA_LAST, 0, false, 0, 0);
        ranges = (struct range[]){{LOW_FIRST, mid}, {mid, LOW_FIRST + SEG}, {0}};
        run(SEG, DMA_LAST, 0, false, 0, LOW_FIRST);
    } else if (!strcmp(name, "holes")) {
        low[0].adopted = false;
        low[1].present = false;
        low[2].vmp_q_state = VM_PAGE_ON_FREE_LOCAL_Q;
        low[3].canonical = false;
        low[4].vmp_busy = false;
        low[5].vmp_lopage = true;
        low[6].vmp_cleaning = true;
        low[7].vmp_q_state = VM_PAGE_ON_ACTIVE_Q;
        low[7].vmp_tabled = true;
        low[7].vmp_busy = false;
        low[7].vmp_object = &low[7];
        low[8].vmp_object = &low[8];
        low[9].pn++;
        low[SEG].present = false;
        run(SEG, DMA_LAST, 0, false, 0, LOW_FIRST + SEG + 1);
        run(1, DMA_LAST, 0, false, 0, LOW_FIRST + 10);
    } else if (!strcmp(name, "reserve")) {
        vm_page_free_reserved = vm_page_free_count + 1;
        run(1, DMA_LAST, 0, false, 0, 0);
        vm_page_free_reserved = vm_page_free_count - SEG + 1;
        run(SEG, DMA_LAST, 0, false, 0, 0);
        vm_page_free_reserved = vm_page_free_count - SEG;
        run(SEG, DMA_LAST, 0, false, 0, LOW_FIRST);
    } else if (!strcmp(name, "yield")) {
        for (unsigned i = 0; i < LOW_COUNT - SEG; ++i) low[i].vmp_q_state = VM_PAGE_ON_FREE_LOCAL_Q;
        on_pause = reserve_free_pages;
        run(SEG, DMA_LAST, 0, false, 0, 0);
        assert(pauses);
    } else if (!strcmp(name, "competition")) {
        const unsigned first = MAX_CONSIDERED_BEFORE_YIELD + 1;
        for (unsigned i = 0; i < first; ++i) low[i].vmp_q_state = VM_PAGE_ON_FREE_LOCAL_Q;
        on_pause = take_candidate;
        run(SEG, DMA_LAST, 0, false, 0, LOW_FIRST + first + 1);
        assert(pauses && !low[first].taken && !low[first].zeroed);
    } else if (!strcmp(name, "retry")) {
        low[0].vmp_q_state = VM_PAGE_ON_FREE_LOCAL_Q;
        on_collect = collect_page;
        run(1, LOW_FIRST, 0, false, 0, LOW_FIRST);
        assert(collections);
    } else if (!strcmp(name, "empty")) {
        ranges = (struct range[]){{0}};
        run(1, DMA_LAST, 0, false, 0, 0);
        assert(collections);
    } else if (!strcmp(name, "linear")) {
        run(1, 0, 0, false, 0, HIGH_FIRST + 1);
        assert(vm_page_find_contiguous_last_idx == 2);
        run(1, HIGH_FIRST, 0, false, KMA_LOMEM, HIGH_FIRST);
        assert(vm_page_lomem_find_contiguous_last_idx == 1 && vm_page_find_contiguous_last_idx == 2);
    } else if (!strcmp(name, "wire")) {
        run(SEG, DMA_LAST, 0, true, 0, LOW_FIRST);
    } else assert(false);
    return 0;
}
"""


class LowMemory(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(tmp.cleanup)
        cls.binary = Path(tmp.name) / "test-cpm"
        cmd = shlex.split(os.environ.get("CC", "cc"))
        subprocess.run([*cmd, "-std=gnu11", "-x", "c", "-", "-o", cls.binary],
                       input=source(XNU), text=True, check=True)

    def check_case(self, name):
        result = subprocess.run([self.binary, name], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_io_dispatch(self):
        self.check_case("io")

    def test_alignment_inclusive_end_and_reallocation(self):
        self.check_case("endpoint")

    def test_pmap_bounds_and_unordered_ranges(self):
        self.check_case("boundaries")

    def test_split_ranges_and_gap(self):
        self.check_case("split")

    def test_holes_ownership_and_busy_pages(self):
        self.check_case("holes")

    def test_free_reserve(self):
        self.check_case("reserve")

    def test_reserve_changed_during_yield(self):
        self.check_case("yield")

    def test_first_candidate_taken_during_yield(self):
        self.check_case("competition")

    def test_retry_after_reclamation(self):
        self.check_case("retry")

    def test_no_outside_pages(self):
        self.check_case("empty")

    def test_linear_cursors_and_wrap(self):
        self.check_case("linear")

    def test_wired_accounting(self):
        self.check_case("wire")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path, nargs="?")
    parser.add_argument("--xnu-root", type=Path)
    args, rest = parser.parse_known_args()
    XNU = args.xnu_root or args.tree
    if XNU is None or (args.xnu_root and args.tree):
        parser.error("supply one patched XNU root")
    unittest.main(argv=[sys.argv[0], *rest])
