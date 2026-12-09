/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Morello 128-bit CASP and integer STXP fault address and alignment priority:
 * - A 16-byte-aligned 128-bit CASP to a read-only page must report a write
 *   permission Data Abort (DFSC=0x0f, WnR=1) with FAR_EL1 == VA_RO (not
 *   VA_RO + 4 from an internal clean_addr + 4 probe hack).
 * - An unaligned 128-bit CASP (VA_RO + 8) to a read-only page must report an
 *   Alignment Fault (DFSC=0x21) with FAR_EL1 == VA_RO + 8 rather than a
 *   permission fault at VA_RO + 12.
 * - A mixed-size LDXR (8-byte aligned at VA_RO + 8) followed by a 128-bit
 *   STXP at VA_RO + 8 must report an Alignment Fault (DFSC=0x21) rather than
 *   a permission fault.
 *
 * Note: This test was AI-generated for the tests/cheri regression suite.
 * Exit status: 0 pass, 1 aligned CASP did not fault, 2 aligned CASP wrong
 * ESR/ELR, 3 aligned CASP wrong FAR_EL1, 4 unaligned CASP did not fault, 5
 * unaligned CASP wrong ESR (expected Alignment Fault 0x21), 6 unaligned CASP
 * wrong FAR_EL1, 7 unaligned STXP did not fault, 8 unaligned STXP wrong ESR
 * (expected Alignment Fault 0x21), 9 unaligned STXP wrong FAR_EL1, 10
 * unexpected exception.
 */
#include "morello.h"

#define VA_RO 0x40201000UL

static uint64_t l1[512] ALIGNED(PAGE_SIZE);
static uint64_t l2[512] ALIGNED(PAGE_SIZE);
static uint64_t l3[512] ALIGNED(PAGE_SIZE);
static uint8_t data_page[PAGE_SIZE] ALIGNED(PAGE_SIZE);

extern const char casp_aligned_insn[];
extern const char casp_unaligned_insn[];
extern const char stxp_unaligned_insn[];

static volatile uint64_t fault_count;
static volatile uint64_t last_esr;
static volatile uint64_t last_elr;
static volatile uint64_t last_far;

bool on_sync_exception(uint64_t esr, uint64_t elr)
{
    uint64_t ec = (esr >> 26) & 0x3f;
    uint64_t far = 0;
    check(ec == 0x25, 10);
    asm volatile("mrs %0, far_el1" : "=r"(far));
    fault_count++;
    last_esr = esr;
    last_elr = elr;
    last_far = far;
    return true;
}

int test_main(void)
{
    l1[1] = (uintptr_t)l2 | 3;
    l2[0] = 0x40000000ULL | MORELLO_PTE_ATTRS | 1;
    l2[1] = (uintptr_t)l3 | 3;
    l3[1] = (uintptr_t)data_page | MORELLO_PTE_ATTRS_NO_SC |
            MORELLO_PTE_AP_RO | 3;
    morello_enable_mmu(l1);

    /* Aligned 128-bit CASP on RO page must report FAR_EL1 == VA_RO. */
    fault_count = 0;
    {
        register uintptr_t x6 asm("x6") = VA_RO;
        asm volatile(
            "mov x0, #0\n\t"
            "mov x1, #0\n\t"
            "mov x2, #1\n\t"
            "mov x3, #2\n\t"
            ".globl casp_aligned_insn\n\t"
            "casp_aligned_insn:\n\t"
            "CASPAL_X 0, 2, 6\n\t"
            :: "r"(x6) : "x0", "x1", "x2", "x3", "memory");
    }
    check(fault_count == 1, 1);
    check(last_elr == (uintptr_t)casp_aligned_insn, 2);
    check(((last_esr >> 6) & 1) == 1 && (last_esr & 0x3f) == 0x0f, 2);
    check(last_far == VA_RO, 3);

    /* Unaligned 128-bit CASP on RO page must raise Alignment Fault (0x21). */
    fault_count = 0;
    {
        register uintptr_t x6 asm("x6") = VA_RO + 8;
        asm volatile(
            "mov x0, #0\n\t"
            "mov x1, #0\n\t"
            "mov x2, #1\n\t"
            "mov x3, #2\n\t"
            ".globl casp_unaligned_insn\n\t"
            "casp_unaligned_insn:\n\t"
            "CASPAL_X 0, 2, 6\n\t"
            :: "r"(x6) : "x0", "x1", "x2", "x3", "memory");
    }
    check(fault_count == 1, 4);
    check(last_elr == (uintptr_t)casp_unaligned_insn, 5);
    check((last_esr & 0x3f) == 0x21, 5);
    check(last_far == VA_RO + 8, 6);

    /* Mixed-size 8B LDXR -> 16B STXP at VA_RO + 8 must raise Alignment. */
    fault_count = 0;
    {
        register uintptr_t x0 asm("x0") = VA_RO + 8;
        register uintptr_t status asm("x4") = 0xdead;
        asm volatile(
            "ldxr x2, [x0]\n\t"
            "mov  x5, #0x55\n\t"
            "mov  x6, #0x66\n\t"
            ".globl stxp_unaligned_insn\n\t"
            "stxp_unaligned_insn:\n\t"
            "stxp w4, x5, x6, [x0]\n\t"
            : "+r"(status)
            : "r"(x0)
            : "x2", "x5", "x6", "memory");
    }
    check(fault_count == 1, 7);
    check(last_elr == (uintptr_t)stxp_unaligned_insn, 8);
    check((last_esr & 0x3f) == 0x21, 8);
    check(last_far == VA_RO + 8, 9);
    return 0;
}
