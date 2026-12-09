/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Cross-capability unaligned stores must probe the actual [vaddr, vaddr+size)
 * access range rather than capability-aligned [offset, offset+CHERI_CAP_SIZE):
 * - An unaligned 8-byte store to VA_RO + 12 on a read-only Sv39 page must
 *   report mtval == VA_RO + 12 (not the capability-aligned VA_RO).
 * - An unaligned 8-byte store to pmp_buf + 12 when TOR PMP permits [buf+8,
 *   buf+24) and denies [buf, buf+8) and [buf+24, buf+32) must succeed without
 *   raising a spurious Store Access Fault.
 *
 * Note: This test was AI-generated for the tests/cheri regression suite.
 * Exit status: 0 pass, 1 RO unaligned store did not trap, 2 wrong mcause,
 * 3 wrong mtval (rounded down to capability boundary), 4 spurious PMP Store
 * Access Fault on legal unaligned store, 5 stored bytes not written.
 */
#include "rvy.h"

#define VA_RO             0x40000000UL
#define SATP_SV39         (8ULL << 60)
#define MSTATUS_MPP       (3ULL << 11)
#define MSTATUS_MPP_S     (1ULL << 11)
#define MSTATUS_MPRV      (1ULL << 17)
#define MENVCFG_Y         (1ULL << 9)

#define PTE_V             (1ULL << 0)
#define PTE_R             (1ULL << 1)
#define PTE_A             (1ULL << 6)
#define PTE_D             (1ULL << 7)
#define PTE_Y             (1ULL << 58)

#define CAUSE_STORE_PAGE  15UL

#define PMP_R             (1ULL << 0)
#define PMP_W             (1ULL << 1)
#define PMP_X             (1ULL << 2)
#define PMP_TOR           (1ULL << 3)
#define PMP_NAPOT         (3ULL << 3)

static uint64_t l2_pt[512] ALIGNED(PAGE_SIZE);
static uint64_t l1_pt[512] ALIGNED(PAGE_SIZE);
static uint64_t l0_pt[512] ALIGNED(PAGE_SIZE);
static uint8_t ro_page[PAGE_SIZE] ALIGNED(PAGE_SIZE);
static uint8_t pmp_page[PAGE_SIZE] ALIGNED(PAGE_SIZE);

static volatile uintptr_t trap_count;
static volatile uintptr_t last_mcause;
static volatile uintptr_t last_mtval;

__attribute__((aligned(16), naked)) static void trap_handler(void)
{
    asm volatile(
        /* Clear MPRV before touching M-mode globals. */
        "csrw mscratch, t0\n\t"
        "li   t0, (1 << 17)\n\t"
        "csrc mstatus, t0\n\t"
        "csrr t0, mscratch\n\t"
        "addi sp, sp, -24\n\t"
        "sd   t0, 0(sp)\n\t"
        "sd   t1, 8(sp)\n\t"
        "sd   t2, 16(sp)\n\t"
        "csrr t0, mcause\n\t"
        "la   t1, last_mcause\n\t"
        "sd   t0, 0(t1)\n\t"
        "csrr t0, mtval\n\t"
        "la   t1, last_mtval\n\t"
        "sd   t0, 0(t1)\n\t"
        "la   t1, trap_count\n\t"
        "ld   t2, 0(t1)\n\t"
        "addi t2, t2, 1\n\t"
        "sd   t2, 0(t1)\n\t"
        "csrr t0, mepc\n\t"
        "addi t0, t0, 4\n\t"
        "csrw mepc, t0\n\t"
        "ld   t2, 16(sp)\n\t"
        "ld   t1, 8(sp)\n\t"
        "ld   t0, 0(sp)\n\t"
        "addi sp, sp, 24\n\t"
        "mret\n\t");
}

static uint64_t make_pte(const void *pa, uint64_t flags)
{
    return (((uintptr_t)pa >> 12) << 10) | flags;
}

int test_main(void)
{
    uintptr_t handler_addr = (uintptr_t)trap_handler;
    asm volatile(
        "csrrs  t0, 0x03f, x0\n\t"
        "YADDRW t0, t0, %0\n\t"
        "csrw   mtvec, t0\n\t"
        :: "r"(handler_addr) : "t0", "memory");

    /* Part 1: Sv39 read-only 4 KiB page, catch-all PMP. */
    l2_pt[1] = make_pte(l1_pt, PTE_V);
    l1_pt[0] = make_pte(l0_pt, PTE_V);
    l0_pt[0] = make_pte(ro_page, PTE_Y | PTE_D | PTE_A | PTE_R | PTE_V);

    uint64_t satp = SATP_SV39 | ((uintptr_t)l2_pt >> 12);
    uint64_t menv = MENVCFG_Y;
    uint64_t pmp_all = ~0ULL;
    uint64_t pmp_all_cfg = PMP_NAPOT | PMP_R | PMP_W | PMP_X;
    asm volatile(
        "csrw pmpaddr0, %0\n\t"
        "csrw pmpcfg0, %1\n\t"
        "csrs 0x30a, %2\n\t"
        "csrw satp, %3\n\t"
        "sfence.vma\n\t"
        :: "r"(pmp_all), "r"(pmp_all_cfg), "r"(menv), "r"(satp) : "memory");

    uint64_t mprv_s = MSTATUS_MPRV | MSTATUS_MPP_S;
    uint64_t mpp_clear = MSTATUS_MPP | MSTATUS_MPRV;
    uintptr_t fault_va = VA_RO + 12;

    trap_count = 0;
    last_mcause = 0;
    last_mtval = 0;
    asm volatile(
        "csrc mstatus, %0\n\t"
        "csrs mstatus, %1\n\t"
        "sd   %2, 0(%3)\n\t"
        "csrc mstatus, %0\n\t"
        :: "r"(mpp_clear), "r"(mprv_s), "r"(0x1122334455667788ULL),
           "r"(fault_va)
        : "memory");

    check(trap_count == 1, 1);
    check(last_mcause == CAUSE_STORE_PAGE, 2);
    check(last_mtval == fault_va, 3);

    /*
     * Part 2: Fine-grained TOR PMP allowing [pmp_page+8, pmp_page+24) while
     * denying [pmp_page, pmp_page+8) and [pmp_page+24, pmp_page+32). An
     * unaligned 8-byte store to pmp_page+12 touches only [12..19] and must
     * succeed without faulting on the denied adjacent bytes.
     */
    uintptr_t base = (uintptr_t)pmp_page;
    uint64_t p0 = base >> 2;
    uint64_t p1 = (base + 8) >> 2;
    uint64_t p2 = (base + 24) >> 2;
    uint64_t p3 = (base + 32) >> 2;
    uint64_t p4 = ~0ULL;
    uint64_t cfg = ((PMP_TOR | PMP_R | PMP_W | PMP_X) << 0) |
                   ((PMP_TOR) << 8) |
                   ((PMP_TOR | PMP_R | PMP_W) << 16) |
                   ((PMP_TOR) << 24) |
                   ((PMP_NAPOT | PMP_R | PMP_W | PMP_X) << 32);
    asm volatile(
        "csrw satp, zero\n\t"
        "csrw pmpaddr0, %0\n\t"
        "csrw pmpaddr1, %1\n\t"
        "csrw pmpaddr2, %2\n\t"
        "csrw pmpaddr3, %3\n\t"
        "csrw pmpaddr4, %4\n\t"
        "csrw pmpcfg0, %5\n\t"
        "sfence.vma\n\t"
        :: "r"(p0), "r"(p1), "r"(p2), "r"(p3), "r"(p4), "r"(cfg) : "memory");

    uint64_t val = 0xaabbccddeeff0011ULL;
    trap_count = 0;
    asm volatile(
        "csrc mstatus, %0\n\t"
        "csrs mstatus, %1\n\t"
        "sd   %2, 12(%3)\n\t"
        "csrc mstatus, %0\n\t"
        :: "r"(mpp_clear), "r"(mprv_s), "r"(val), "r"(base)
        : "memory");

    check(trap_count == 0, 4);
    uint64_t readback = 0;
    for (int i = 0; i < 8; i++) {
        readback |= ((uint64_t)pmp_page[12 + i]) << (i * 8);
    }
    check(readback == val, 5);
    return 0;
}
