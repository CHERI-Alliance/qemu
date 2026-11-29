/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * LR.Y on untagged memory (ivshmem-plain PCI BAR, ram->cheri_tags == NULL)
 * must perform a single load for both the destination register and the
 * internal reservation snapshot. If lr_c_impl() reads memory twice, an
 * intervening write A -> B between the two loads followed by restoring A
 * causes LR.Y to return B while reserving A, letting SC.Y succeed against A.
 *
 * Driven deterministically by rv64y-lr-untagged-double-load.gdb via gdb_gate.
 *
 * Note: This test was AI-generated for the tests/cheri regression suite.
 * Exit status: 0 pass, 1 LR.Y returned CAP_B yet SC.Y succeeded against CAP_A.
 */
#include "rvy.h"

#define PCIE_ECAM_DEV1 0x30008000UL
#define UNTAGGED_BAR   0x40000000UL
#define CAP_A          0xaaaa0000ULL
#define CAP_B          0xbbbb0000ULL
#define CAP_C          0xcccc0000ULL

/* Referenced by rv64y-lr-untagged-double-load.gdb. */
volatile uint32_t gdb_gate;
volatile uint32_t stop_flag;

static struct cap_slot cap_a_slot;
static struct cap_slot cap_b_slot;
static struct cap_slot cap_c_slot;
static uint32_t start_bar;

void secondary_main(unsigned long hartid)
{
    if (hartid != 1) {
        return;
    }
    barrier_wait(&start_bar, 2);
    while (!atomic_load_acquire(&gdb_gate)) {
    }
    rvy_alternate_sy_until_stop((void *)UNTAGGED_BAR, &cap_b_slot, &cap_a_slot,
                                &stop_flag);
}

int test_main(void)
{
    /* Map ivshmem-plain PCI 00:01.0 BAR2 to UNTAGGED_BAR and enable MEM. */
    volatile uint32_t *bar2 = (volatile uint32_t *)(PCIE_ECAM_DEV1 + 0x18);
    volatile uint16_t *cmd = (volatile uint16_t *)(PCIE_ECAM_DEV1 + 0x04);
    bar2[0] = (uint32_t)UNTAGGED_BAR;
    bar2[1] = 0;
    *cmd = 2;
    asm volatile("fence iorw, iorw" ::: "memory");

    rvy_store_ddc_addr(&cap_a_slot, CAP_A);
    rvy_store_ddc_addr(&cap_b_slot, CAP_B);
    rvy_store_ddc_addr(&cap_c_slot, CAP_C);
    rvy_store_ddc_addr((void *)UNTAGGED_BAR, CAP_A);

    barrier_wait(&start_bar, 2);

    uintptr_t loaded = 0;
    uintptr_t sc_failed = 1;
    asm volatile(
        "LY   t1, 0(%2)\n\t"
        "LR_Y t0, %3\n\t"
        "mv   %0, t0\n\t"
        "SC_Y %1, %3, t1\n\t"
        : "=&r"(loaded), "=&r"(sc_failed)
        : "r"(&cap_c_slot), "r"((void *)UNTAGGED_BAR)
        : "t0", "t1", "memory");

    atomic_store_release(&stop_flag, 1);

    if (loaded == CAP_B) {
        check(sc_failed != 0, 1);
    }
    return 0;
}
