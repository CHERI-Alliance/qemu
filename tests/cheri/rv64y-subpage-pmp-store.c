/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Stores and capability RMWs to a 4 KiB page split by a sub-page RISC-V PMP
 * region set TLB_INVALID_MASK on the TLB entry (tlb_set_page_full). After
 * cheri_tag_store_begin() or a cap RMW helper acquires a tagblock write lock,
 * the store/load must not re-enter tlb_fill() while holding the tag lock
 * (which aborts on assert(cpu->cheri_txn.nheld == 0) in debug builds and can
 * deadlock RISC-V PTW A/D updates in release builds).
 *
 * Also exercises AMOSWAP.Y on a sub-page PMP MMIO address (CLINT mtimecmp),
 * where cheri_tag_get() previously re-probed probe_read_fast() when
 * host_addr == NULL while nheld > 0.
 *
 * Note: This test was AI-generated for the tests/cheri regression suite.
 * Exit status: 0 pass, 1 SY tag not set, 2 scalar store did not clear tag or
 * write data, 3 AMOSWAP.Y returned wrong value or tag, 10 unexpected trap.
 */
#include "rvy.h"

#define CLINT_MTIMECMP 0x02004000UL
#define MSTATUS_MPP    (3ULL << 11)
#define MSTATUS_MPP_S  (1ULL << 11)
#define MSTATUS_MPRV   (1ULL << 17)

#define PMP_R          (1ULL << 0)
#define PMP_W          (1ULL << 1)
#define PMP_X          (1ULL << 2)
#define PMP_NAPOT      (3ULL << 3)
#define PMP_RWX_NAPOT  (PMP_NAPOT | PMP_R | PMP_W | PMP_X)

static struct cap_slot pmp_page[PAGE_SIZE / sizeof(struct cap_slot)]
    ALIGNED(PAGE_SIZE);
static struct cap_slot swap_in;

__attribute__((aligned(16), naked)) static void trap_handler(void)
{
    asm volatile(
        "li   t0, (1 << 17)\n\t"
        "csrc mstatus, t0\n\t"
        "li   a0, 10\n\t"
        "tail exit_test\n\t");
}

static uint64_t pmp_napot_addr(uintptr_t base, size_t size)
{
    return (base >> 2) | ((size >> 3) - 1);
}

int test_main(void)
{
    uintptr_t handler_addr = (uintptr_t)trap_handler;
    asm volatile(
        "csrrs  t0, 0x03f, x0\n\t"
        "YADDRW t0, t0, %0\n\t"
        "csrw   mtvec, t0\n\t"
        :: "r"(handler_addr) : "t0", "memory");

    rvy_store_ddc_addr(&swap_in, 0x55667788ULL);

    /*
     * Configure 64-byte sub-page NAPOT PMP entries covering pmp_page[0..3]
     * and CLINT_MTIMECMP, followed by a catch-all NAPOT entry. Both 4 KiB
     * pages are split by PMP so QEMU fills their TLB entries with
     * TLB_INVALID_MASK set.
     */
    uint64_t pmp0 = pmp_napot_addr((uintptr_t)&pmp_page[0], 64);
    uint64_t pmp1 = pmp_napot_addr(CLINT_MTIMECMP, 64);
    uint64_t pmp2 = ~0ULL;
    uint64_t cfg = PMP_RWX_NAPOT | (PMP_RWX_NAPOT << 8) |
                   (PMP_RWX_NAPOT << 16);
    asm volatile(
        "csrw pmpaddr0, %0\n\t"
        "csrw pmpaddr1, %1\n\t"
        "csrw pmpaddr2, %2\n\t"
        "csrw pmpcfg0, %3\n\t"
        "sfence.vma\n\t"
        :: "r"(pmp0), "r"(pmp1), "r"(pmp2), "r"(cfg) : "memory");

    uint64_t mprv_s = MSTATUS_MPRV | MSTATUS_MPP_S;
    uint64_t mpp_clear = MSTATUS_MPP | MSTATUS_MPRV;
    uint64_t scalar_val = 0x1122334455667788ULL;

    /* Tagged SY + scalar SD to sub-page PMP RAM under MPRV=1, MPP=S. */
    asm volatile(
        "csrc   mstatus, %0\n\t"
        "csrs   mstatus, %1\n\t"
        "csrrs  t0, 0x03f, x0\n\t"
        "YADDRW t0, t0, %2\n\t"
        "SY     t0, 0(%2)\n\t"
        "csrc   mstatus, %0\n\t"
        :: "r"(mpp_clear), "r"(mprv_s), "r"(&pmp_page[0])
        : "t0", "memory");
    check(rvy_load_cap_tag(&pmp_page[0], NULL), 1);

    asm volatile(
        "csrc mstatus, %0\n\t"
        "csrs mstatus, %1\n\t"
        "sd   %3, 0(%2)\n\t"
        "csrc mstatus, %0\n\t"
        :: "r"(mpp_clear), "r"(mprv_s), "r"(&pmp_page[0]), "r"(scalar_val)
        : "memory");
    check(!rvy_load_cap_tag(&pmp_page[0], NULL), 2);
    check(pmp_page[0].words[0] == scalar_val, 2);

    /* Capability RMW (AMOSWAP.Y) on sub-page PMP RAM. */
    uintptr_t old_addr = 0;
    uintptr_t old_tag = 0;
    asm volatile(
        "LY        t1, 0(%4)\n\t"
        "csrc      mstatus, %2\n\t"
        "csrs      mstatus, %3\n\t"
        "AMOSWAP_Y t0, %5, t1\n\t"
        "csrc      mstatus, %2\n\t"
        "YTAGR     %1, t0\n\t"
        "mv        %0, t0\n\t"
        : "=&r"(old_addr), "=&r"(old_tag)
        : "r"(mpp_clear), "r"(mprv_s), "r"(&swap_in), "r"(&pmp_page[0])
        : "t0", "t1", "memory");
    check(old_tag == 0 && old_addr == scalar_val, 3);
    uintptr_t new_addr = 0;
    check(rvy_load_cap_tag(&pmp_page[0], &new_addr) &&
          new_addr == 0x55667788ULL, 3);

    /* Capability RMW (AMOSWAP.Y) on sub-page PMP MMIO (host == NULL). */
    volatile uint64_t *mtimecmp = (volatile uint64_t *)CLINT_MTIMECMP;
    mtimecmp[0] = ~0ULL;
    mtimecmp[1] = ~0ULL;
    asm volatile(
        "csrc      mstatus, %0\n\t"
        "csrs      mstatus, %1\n\t"
        "AMOSWAP_Y t0, %2, zero\n\t"
        "csrc      mstatus, %0\n\t"
        :: "r"(mpp_clear), "r"(mprv_s), "r"(CLINT_MTIMECMP)
        : "t0", "memory");
    mtimecmp[0] = ~0ULL;
    mtimecmp[1] = ~0ULL;
    return 0;
}
