/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Atomic RMW instructions on a write-only page (ARMv8 Stage-2 S2AP=0b10),
 * including the top virtual page 0xfffffffffffff000 where an unfilled
 * entry->addr_read sentinel (-1) aliases the page address once
 * TLB_INVALID_MASK is masked off:
 * - Both capability SWP and 64-bit integer LSE SWP on 0xfffffffffffff000 must
 *   raise a Stage-2 read permission Data Abort to EL2 (EC=0x24, DFSC=0x0f)
 *   and leave the existing tagged capability in memory untouched, rather than
 *   taking a false TLB hit on addr_read == -1 and hitting io_readx() or
 *   overwriting the page.
 * - Both instructions on a non-top write-only page must likewise raise a
 *   Stage-2 permission fault cleanly without calling tlb_fill() while a tag
 *   block lock is held (assert(cpu->cheri_txn.nheld == 0)).
 *
 * Note: This test was AI-generated for the tests/cheri regression suite.
 * Exit status: 0 pass, 1 plain store to VA_TOP failed or wrong data, 2 plain
 * load from VA_TOP did not fault as expected, 3 SWP_CAP on VA_TOP did not
 * fault to EL2, 4 SWP_CAP on VA_TOP wrong fault syndrome, 5 SWP_CAP on VA_TOP
 * clobbered memory, 6 LSE SWP on VA_TOP did not fault to EL2, 7 LSE SWP on
 * VA_TOP wrong fault syndrome, 8 LSE SWP on VA_TOP clobbered memory, 9 SWP_CAP
 * on VA_WO failed, 10 unexpected EL2 exception, 11 LSE SWP on VA_WO failed,
 * 12 not booted in EL2, 13 unexpected EL1 synchronous exception.
 */
#include "morello.h"

#define IPA_WO   0x40200000ULL
#define IPA_RW   0x40201000ULL
#define VA_WO    0x40200000UL
#define VA_RW    0x40201000UL
#define VA_TOP   0xfffffffffffff000ULL

/* Stage-2 4 KiB granule, 39-bit IPA starting at L1, 40-bit PA, HWU enabled */
#define VTCR_EL2_VAL   ((25ULL << 0) | (1ULL << 6) | (1ULL << 8) | \
                        (1ULL << 10) | (3ULL << 12) | (2ULL << 16) | \
                        (0xfULL << 25) | (1ULL << 31))

/* Stage-2 leaf attributes: Normal WB, SH=IS, AF, SC, LC=01, S2AP={RW,WO} */
#define S2_PTE_BASE    ((0xfULL << 2) | (3ULL << 8) | (1ULL << 10) | \
                        (1ULL << 60) | (1ULL << 61))
#define S2_PTE_RW      (S2_PTE_BASE | (3ULL << 6))
#define S2_PTE_WO      (S2_PTE_BASE | (2ULL << 6))

/* Stage-1 TCR_EL1 with both TTBR0_EL1 and TTBR1_EL1 (39-bit, 4 KiB, HWU) */
#define TCR_EL1_BOTH   ((25ULL << 0) | (1ULL << 8) | (1ULL << 10) | \
                        (3ULL << 12) | (25ULL << 16) | (1ULL << 24) | \
                        (1ULL << 26) | (3ULL << 28) | (2ULL << 30) | \
                        (2ULL << 32) | (1ULL << 41) | (1ULL << 42) | \
                        (0xfULL << 43) | (0xfULL << 47))

#define HCR_EL2_VM     (1ULL << 0)
#define HCR_EL2_RW     (1ULL << 31)
#define SPSR_EL1H      0x3c5ULL

asm(
    ".macro MSR_CVBAR_EL2 ct\n\t"
    ".inst 0xc28cc000 | (\\ct)\n\t"
    ".endm\n\t"
    ".macro MRS_CELR_EL2 ct\n\t"
    ".inst 0xc29c4020 | (\\ct)\n\t"
    ".endm\n\t"
    ".macro MSR_CELR_EL2 ct\n\t"
    ".inst 0xc28c4020 | (\\ct)\n\t"
    ".endm\n\t"
    ".macro MSR_CSP_EL1 ct\n\t"
    ".inst 0xc28c4100 | (\\ct)\n\t"
    ".endm\n\t"
    ".macro SWP_X rs, rt, xn\n\t"
    ".inst 0xf8208000 | ((\\rs) << 16) | ((\\xn) << 5) | (\\rt)\n\t"
    ".endm\n\t"
);

static uint64_t s2_l1[512] ALIGNED(PAGE_SIZE);
static uint64_t s2_l2[512] ALIGNED(PAGE_SIZE);
static uint64_t s2_l3[512] ALIGNED(PAGE_SIZE);

static uint64_t s1_lo_l1[512] ALIGNED(PAGE_SIZE);
static uint64_t s1_lo_l2[512] ALIGNED(PAGE_SIZE);
static uint64_t s1_lo_l3[512] ALIGNED(PAGE_SIZE);

static uint64_t s1_hi_l1[512] ALIGNED(PAGE_SIZE);
static uint64_t s1_hi_l2[512] ALIGNED(PAGE_SIZE);
static uint64_t s1_hi_l3[512] ALIGNED(PAGE_SIZE);

static uint8_t data_page[PAGE_SIZE] ALIGNED(PAGE_SIZE);
static uint8_t el1_stack[PAGE_SIZE] ALIGNED(PAGE_SIZE);

extern const char ldr_top_insn[];
extern const char swp_cap_top_insn[];
extern const char swp_x_top_insn[];
extern const char swp_cap_wo_insn[];
extern const char swp_x_wo_insn[];

static volatile uint64_t el2_fault_count;
static volatile uint64_t el2_last_esr;
static volatile uint64_t el2_last_elr;

/* Exit via EL2 so semihosting runs without Stage-2 active. */
__attribute__((noreturn))
static void el1_exit(int code)
{
    register uint64_t x0 asm("x0") = (uint64_t)(unsigned int)code;
    asm volatile("hvc #0" :: "r"(x0) : "memory");
    __builtin_unreachable();
}

static inline void el1_check(bool cond, int code)
{
    if (!cond) {
        el1_exit(code);
    }
}

/* Any synchronous abort delivered to EL1 instead of EL2 is a test failure. */
bool on_sync_exception(uint64_t esr, uint64_t elr)
{
    (void)esr;
    (void)elr;
    el1_exit(13);
}

__attribute__((used))
static void on_el2_sync_exception(uint64_t esr, uint64_t elr, uint64_t x0)
{
    uint64_t ec = (esr >> 26) & 0x3f;
    if (ec == 0x16) {
        exit_test((int)x0);
    }
    check(ec == 0x24, 10);
    el2_fault_count++;
    el2_last_esr = esr;
    el2_last_elr = elr;
}

__attribute__((used, noreturn))
static void el2_unexpected_exc(void)
{
    exit_test(10);
}

__attribute__((naked, used))
static void el2_sync_entry(void)
{
    asm volatile(
        "sub  sp, sp, #176\n\t"
        "stp  x0, x1, [sp, #0]\n\t"
        "stp  x2, x3, [sp, #16]\n\t"
        "stp  x4, x5, [sp, #32]\n\t"
        "stp  x6, x7, [sp, #48]\n\t"
        "stp  x8, x9, [sp, #64]\n\t"
        "stp  x10, x11, [sp, #80]\n\t"
        "stp  x12, x13, [sp, #96]\n\t"
        "stp  x14, x15, [sp, #112]\n\t"
        "stp  x16, x17, [sp, #128]\n\t"
        "stp  x18, x29, [sp, #144]\n\t"
        "str  x30, [sp, #160]\n\t"
        "mov  x2, x0\n\t"
        "mrs  x0, esr_el2\n\t"
        "mrs  x1, elr_el2\n\t"
        "bl   on_el2_sync_exception\n\t"
        "MRS_CELR_EL2 0\n\t"
        "add  x1, x0, #4\n\t"
        "SCVALUE 0, 0, 1\n\t"
        "MSR_CELR_EL2 0\n\t"
        "ldr  x30, [sp, #160]\n\t"
        "ldp  x18, x29, [sp, #144]\n\t"
        "ldp  x16, x17, [sp, #128]\n\t"
        "ldp  x14, x15, [sp, #112]\n\t"
        "ldp  x12, x13, [sp, #96]\n\t"
        "ldp  x10, x11, [sp, #80]\n\t"
        "ldp  x8, x9, [sp, #64]\n\t"
        "ldp  x6, x7, [sp, #48]\n\t"
        "ldp  x4, x5, [sp, #32]\n\t"
        "ldp  x2, x3, [sp, #16]\n\t"
        "ldp  x0, x1, [sp, #0]\n\t"
        "add  sp, sp, #176\n\t"
        "eret\n\t");
}

__attribute__((naked, aligned(2048)))
static void el2_vectors(void)
{
    asm volatile(
        ".set el2_vec_i, 0\n\t"
        ".rept 16\n\t"
        ".balign 128\n\t"
        ".if el2_vec_i == 8\n\t"
        "b el2_sync_entry\n\t"
        ".else\n\t"
        "b el2_unexpected_exc\n\t"
        ".endif\n\t"
        ".set el2_vec_i, el2_vec_i + 1\n\t"
        ".endr\n\t");
}

static void enable_el1_mmu_both(void)
{
    uint64_t mair = 0xff;
    uint64_t tcr = TCR_EL1_BOTH;

    s1_lo_l1[1] = (uintptr_t)s1_lo_l2 | 3;
    s1_lo_l2[0] = 0x40000000ULL | MORELLO_PTE_ATTRS | 1;
    s1_lo_l2[1] = (uintptr_t)s1_lo_l3 | 3;
    s1_lo_l3[0] = IPA_WO | MORELLO_PTE_ATTRS | 3;
    s1_lo_l3[1] = IPA_RW | MORELLO_PTE_ATTRS | 3;

    s1_hi_l1[511] = (uintptr_t)s1_hi_l2 | 3;
    s1_hi_l2[511] = (uintptr_t)s1_hi_l3 | 3;
    s1_hi_l3[511] = IPA_WO | MORELLO_PTE_ATTRS | 3;

    asm volatile(
        "dsb sy\n\t"
        "msr mair_el1, %0\n\t"
        "msr tcr_el1, %1\n\t"
        "msr ttbr0_el1, %2\n\t"
        "msr ttbr1_el1, %3\n\t"
        "isb\n\t"
        "mrs %0, sctlr_el1\n\t"
        "orr %0, %0, #1\n\t"
        "msr sctlr_el1, %0\n\t"
        "isb\n\t"
        : "+r"(mair)
        : "r"(tcr), "r"(s1_lo_l1), "r"(s1_hi_l1)
        : "memory");
}

__attribute__((noreturn))
static void el1_main(void)
{
    enable_el1_mmu_both();

    void *rw_ptr = (void *)VA_RW;
    void *wo_ptr = (void *)VA_WO;
    void *top_ptr = (void *)VA_TOP;

    /* Plain store to VA_TOP succeeds; plain load faults to EL2. */
    el2_fault_count = 0;
    morello_store_u64(top_ptr, 0x1111222233334444ULL);
    el1_check(el2_fault_count == 0 &&
              morello_load_u64(rw_ptr) == 0x1111222233334444ULL, 1);

    el2_fault_count = 0;
    {
        uint64_t val = 0;
        asm volatile(
            ".globl ldr_top_insn\n\t"
            "ldr_top_insn:\n\t"
            "ldr %0, [%1]\n\t"
            : "+r"(val)
            : "r"(top_ptr)
            : "memory");
    }
    el1_check(el2_fault_count == 1 &&
              el2_last_elr == (uintptr_t)ldr_top_insn &&
              ((el2_last_esr >> 6) & 1) == 0 &&
              (el2_last_esr & 0x3f) == 0x0f, 2);

    /*
     * Capability SWP on top page 0xfffffffffffff000 (write-only in Stage-2):
     * probe_access_internal / load_helper must not treat addr_read == -1 as a
     * TLB hit via cheri_txn_tlb_hit().
     */
    morello_store_ddc_addr(rw_ptr, 0x1111);
    el2_fault_count = 0;
    {
        register void *x6 asm("x6") = top_ptr;
        asm volatile(
            ".globl swp_cap_top_insn\n\t"
            "swp_cap_top_insn:\n\t"
            "SWP_CAP 31, 3, 6\n\t"
            :: "r"(x6)
            : "x3", "memory");
    }
    el1_check(el2_fault_count == 1, 3);
    el1_check(el2_last_elr == (uintptr_t)swp_cap_top_insn &&
              (el2_last_esr & 0x3f) == 0x0f, 4);
    {
        struct cap_info preserved = morello_load_cap(rw_ptr);
        el1_check(preserved.tag && preserved.addr == 0x1111, 5);
    }

    /*
     * 64-bit integer LSE SWP on top page 0xfffffffffffff000 (write-only in
     * Stage-2): hits load_helper() in single-threaded TCG and
     * atomic_mmu_lookup() in MTTCG while a tag lock is held.
     */
    morello_store_ddc_addr(rw_ptr, 0x2222);
    el2_fault_count = 0;
    {
        register void *x0 asm("x0") = top_ptr;
        register uint64_t x1 asm("x1") = 0xdeadbeefULL;
        asm volatile(
            ".globl swp_x_top_insn\n\t"
            "swp_x_top_insn:\n\t"
            "SWP_X 1, 2, 0\n\t"
            :: "r"(x0), "r"(x1)
            : "x2", "memory");
    }
    el1_check(el2_fault_count == 1, 6);
    el1_check(el2_last_elr == (uintptr_t)swp_x_top_insn &&
              (el2_last_esr & 0x3f) == 0x0f, 7);
    {
        struct cap_info preserved = morello_load_cap(rw_ptr);
        el1_check(preserved.tag && preserved.addr == 0x2222, 8);
    }

    /*
     * Repeat both atomics on a non-top write-only page so the test also
     * catches calling tlb_fill() under an active tag lock once addr_read == -1
     * is rejected by cheri_txn_tlb_hit().
     */
    morello_store_ddc_addr(rw_ptr, 0x3333);
    el2_fault_count = 0;
    {
        register void *x6 asm("x6") = wo_ptr;
        asm volatile(
            ".globl swp_cap_wo_insn\n\t"
            "swp_cap_wo_insn:\n\t"
            "SWP_CAP 31, 3, 6\n\t"
            :: "r"(x6)
            : "x3", "memory");
    }
    {
        struct cap_info preserved = morello_load_cap(rw_ptr);
        el1_check(el2_fault_count == 1 &&
                  el2_last_elr == (uintptr_t)swp_cap_wo_insn &&
                  (el2_last_esr & 0x3f) == 0x0f &&
                  preserved.tag && preserved.addr == 0x3333, 9);
    }

    morello_store_ddc_addr(rw_ptr, 0x4444);
    el2_fault_count = 0;
    {
        register void *x0 asm("x0") = wo_ptr;
        register uint64_t x1 asm("x1") = 0xcafebabeULL;
        asm volatile(
            ".globl swp_x_wo_insn\n\t"
            "swp_x_wo_insn:\n\t"
            "SWP_X 1, 2, 0\n\t"
            :: "r"(x0), "r"(x1)
            : "x2", "memory");
    }
    {
        struct cap_info preserved = morello_load_cap(rw_ptr);
        el1_check(el2_fault_count == 1 &&
                  el2_last_elr == (uintptr_t)swp_x_wo_insn &&
                  (el2_last_esr & 0x3f) == 0x0f &&
                  preserved.tag && preserved.addr == 0x4444, 11);
    }

    el1_exit(0);
}

int test_main(void)
{
    uint64_t current_el;
    asm volatile("mrs %0, CurrentEL" : "=r"(current_el));
    check(current_el == (2ULL << 2), 12);

    /* Install EL2 vector table (both VBAR_EL2 and CVBAR_EL2). */
    {
        register uintptr_t x1 asm("x1") = (uintptr_t)el2_vectors;
        asm volatile(
            "msr vbar_el2, %0\n\t"
            "MRS_DDC 0\n\t"
            "SCVALUE 0, 0, 1\n\t"
            "MSR_CVBAR_EL2 0\n\t"
            "isb\n\t"
            :: "r"(x1)
            : "x0", "memory");
    }

    /* Configure Stage-2 with IPA_WO write-only (S2AP=0b10) and IPA_RW RW. */
    s2_l1[1] = (uintptr_t)s2_l2 | 3;
    s2_l2[0] = 0x40000000ULL | S2_PTE_RW | 1;
    s2_l2[1] = (uintptr_t)s2_l3 | 3;
    s2_l3[0] = (uintptr_t)data_page | S2_PTE_WO | 3;
    s2_l3[1] = (uintptr_t)data_page | S2_PTE_RW | 3;

    uint64_t vtcr = VTCR_EL2_VAL;
    uint64_t hcr = HCR_EL2_RW | HCR_EL2_VM;
    asm volatile(
        "dsb sy\n\t"
        "msr vtcr_el2, %0\n\t"
        "msr vttbr_el2, %1\n\t"
        "msr hcr_el2, %2\n\t"
        "isb\n\t"
        "tlbi vmalls12e1\n\t"
        "dsb sy\n\t"
        "isb\n\t"
        :: "r"(vtcr), "r"(s2_l1), "r"(hcr)
        : "memory");

    /* Drop from EL2 to EL1h with Stage-2 active. */
    {
        register uintptr_t target asm("x1") = (uintptr_t)el1_main;
        register uintptr_t sp1 asm("x2") =
            (uintptr_t)(el1_stack + sizeof(el1_stack));
        register uint64_t spsr asm("x3") = SPSR_EL1H;
        asm volatile(
            "msr spsr_el2, %2\n\t"
            "MRS_DDC 0\n\t"
            "SCVALUE 0, 0, 2\n\t"
            "MSR_CSP_EL1 0\n\t"
            "SCVALUE 0, 0, 1\n\t"
            "MSR_CELR_EL2 0\n\t"
            "isb\n\t"
            "eret\n\t"
            :: "r"(target), "r"(sp1), "r"(spsr)
            : "x0", "memory");
    }

    return 12;
}
