/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * RVWMO store-buffering (Dekker) litmus test and TCG barrier check for CHERI
 * atomic acquire/release ordering (.aqrl):
 * - Phase 1 (LR.Y.AQRL / SC.Y.AQRL): Hart 0 writes x = 1, executes LR.Y.AQRL
 *   on dummy0, and loads y; Hart 1 writes y = 1, executes LR.Y.AQRL on dummy1,
 *   and loads x. Under RVWMO, observing (0, 0) is forbidden. Also executes
 *   SC.Y.AQRL so -d op verifies barriers around lr_c, sc_c, and amoswap_cap.
 * - Phase 2 (AMOSWAP.Y.AQRL): Hart 0 executes AMOSWAP.Y.AQRL writing cap1 to
 *   x_slot and loads y_slot; Hart 1 executes AMOSWAP.Y.AQRL writing cap1 to
 *   y_slot and loads x_slot. Under RVWMO, observing (0, 0) is forbidden.
 *
 * Note: This test was AI-generated for the tests/cheri regression suite.
 * Exit status: 0 pass, 1 LR.Y.AQRL missed store-load barrier (observed 0,0),
 * 2 AMOSWAP.Y.AQRL missed trailing barrier (observed 0,0).
 */
#include "rvy.h"

#define ROUNDS 20000

static volatile uint64_t x_val ALIGNED(64);
static volatile uint64_t y_val ALIGNED(64);
static struct cap_slot x_slot ALIGNED(64);
static struct cap_slot y_slot ALIGNED(64);
static struct cap_slot dummy0 ALIGNED(64);
static struct cap_slot dummy1 ALIGNED(64);
static struct cap_slot cap_one ALIGNED(64);

static volatile uint64_t h1_obs ALIGNED(64);
static volatile uint32_t round_go ALIGNED(64);
static volatile uint32_t round_done ALIGNED(64);
static volatile uint32_t phase ALIGNED(64);
static uint32_t start_bar;

static inline uint64_t hart0_lr_aqrl_step(void)
{
    uint64_t r0;
    asm volatile(
        "li        t0, 1\n\t"
        "sd        t0, 0(%1)\n\t"
        "LR_Y_AQRL zero, %2\n\t"
        "ld        %0, 0(%3)\n\t"
        : "=&r"(r0)
        : "r"(&x_val), "r"(&dummy0), "r"(&y_val)
        : "t0", "memory");
    return r0;
}

static inline uint64_t hart1_lr_aqrl_step(void)
{
    uint64_t r1;
    asm volatile(
        "li        t0, 1\n\t"
        "sd        t0, 0(%1)\n\t"
        "LR_Y_AQRL zero, %2\n\t"
        "ld        %0, 0(%3)\n\t"
        : "=&r"(r1)
        : "r"(&y_val), "r"(&dummy1), "r"(&x_val)
        : "t0", "memory");
    return r1;
}

static inline uint64_t hart0_amoswap_aqrl_step(void)
{
    uint64_t r0;
    asm volatile(
        "LY             t0, 0(%1)\n\t"
        "AMOSWAP_Y_AQRL zero, %2, t0\n\t"
        "ld             %0, 0(%3)\n\t"
        : "=&r"(r0)
        : "r"(&cap_one), "r"(&x_slot), "r"(&y_slot.words[0])
        : "t0", "memory");
    return r0;
}

static inline uint64_t hart1_amoswap_aqrl_step(void)
{
    uint64_t r1;
    asm volatile(
        "LY             t0, 0(%1)\n\t"
        "AMOSWAP_Y_AQRL zero, %2, t0\n\t"
        "ld             %0, 0(%3)\n\t"
        : "=&r"(r1)
        : "r"(&cap_one), "r"(&y_slot), "r"(&x_slot.words[0])
        : "t0", "memory");
    return r1;
}

void secondary_main(unsigned long hartid)
{
    if (hartid != 1) {
        return;
    }
    barrier_wait(&start_bar, 2);
    uint32_t seen = 0;
    for (;;) {
        uint32_t cur;
        do {
            cur = atomic_load_acquire(&round_go);
        } while (cur == seen);
        if (cur == 0xffffffffU) {
            return;
        }
        seen = cur;
        uint32_t p = atomic_load_acquire(&phase);
        uint64_t obs = (p == 1) ? hart1_lr_aqrl_step()
                                : hart1_amoswap_aqrl_step();
        h1_obs = obs;
        atomic_store_release(&round_done, seen);
    }
}

int test_main(void)
{
    rvy_store_ddc_addr(&cap_one, 1);
    rvy_store_null_cap(&dummy0);
    rvy_store_null_cap(&dummy1);
    rvy_store_null_cap(&x_slot);
    rvy_store_null_cap(&y_slot);

    /* Exercise SC.Y.AQRL so -d op checks its barrier emission as well. */
    asm volatile(
        "LR_Y_AQRL t0, %0\n\t"
        "SC_Y_AQRL t1, %0, t0\n\t"
        :: "r"(&dummy0) : "t0", "t1", "memory");

    barrier_wait(&start_bar, 2);

    /* Phase 1: LR.Y.AQRL store-load ordering. */
    atomic_store_release(&phase, 1);
    uint32_t seq = 0;
    for (int i = 0; i < ROUNDS; i++) {
        x_val = 0;
        y_val = 0;
        seq++;
        atomic_store_release(&round_go, seq);
        uint64_t r0 = hart0_lr_aqrl_step();
        while (atomic_load_acquire(&round_done) != seq) {
        }
        check(!(r0 == 0 && h1_obs == 0), 1);
    }

    /* Phase 2: AMOSWAP.Y.AQRL trailing acquire/SC barrier. */
    atomic_store_release(&phase, 2);
    for (int i = 0; i < ROUNDS; i++) {
        x_slot.words[0] = 0;
        y_slot.words[0] = 0;
        seq++;
        atomic_store_release(&round_go, seq);
        uint64_t r0 = hart0_amoswap_aqrl_step();
        while (atomic_load_acquire(&round_done) != seq) {
        }
        check(!(r0 == 0 && h1_obs == 0), 2);
    }

    atomic_store_release(&round_go, 0xffffffffU);
    return 0;
}
