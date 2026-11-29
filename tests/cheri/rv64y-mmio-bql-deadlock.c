/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Cross-page stores straddling tagged RAM into an MMIO page must not hold a
 * CheriTagBlock lock while calling io_writex() -> qemu_mutex_lock_iothread()
 * (Real -> BQL), because concurrent DMA / MMIO writes hold BQL while locking
 * the same CheriTagBlock (BQL -> Real), causing an AB-BA deadlock.
 *
 * - Hart 0 maps dma_page (tagged RAM) adjacent to the fw_cfg MMIO page
 *   (0x10100000, 1-byte write capable at offset 0) via Sv39 and performs
 *   unaligned 2-byte stores across [VA_CROSS + 0xfff, VA_MMIO + 0x000].
 * - Hart 1 concurrently triggers fw_cfg DMA reads of the 16-byte UUID into
 *   dma_page[0..15] (acquiring BQL in io_writex, then dma_page's tag lock in
 *   cheri_phys_memcpy).
 *
 * Note: This test was AI-generated for the tests/cheri regression suite.
 * Exit status: 0 pass, 10 unexpected trap.
 */
#include "rvy.h"

#define VA_CROSS       0x40000000UL
#define VA_MMIO        0x40001000UL
#define CLINT_MTIMECMP 0x02004000UL
#define FW_CFG_BASE    0x10100000UL
#define FW_CFG_DMA_REG 0x10100010UL
#define FW_CFG_CTL     0x0002000aU /* select UUID (2), read */

#define SATP_SV39      (8ULL << 60)
#define MSTATUS_MPP    (3ULL << 11)
#define MSTATUS_MPP_S  (1ULL << 11)
#define MSTATUS_MPRV   (1ULL << 17)
#define MENVCFG_Y      (1ULL << 9)

#define PTE_V          (1ULL << 0)
#define PTE_R          (1ULL << 1)
#define PTE_W          (1ULL << 2)
#define PTE_A          (1ULL << 6)
#define PTE_D          (1ULL << 7)
#define PTE_Y          (1ULL << 58)

#define ITERS          4000

struct fw_cfg_dma_access {
    uint32_t control_be;
    uint32_t length_be;
    uint64_t address_be;
} ALIGNED(16);

static uint64_t l2_pt[512] ALIGNED(PAGE_SIZE);
static uint64_t l1_pt[512] ALIGNED(PAGE_SIZE);
static uint64_t l0_pt[512] ALIGNED(PAGE_SIZE);
/* Also referenced by rv64y-mmio-bql-deadlock.gdb. */
uint8_t dma_page[PAGE_SIZE] ALIGNED(PAGE_SIZE);
volatile uint32_t smp_go;

static struct fw_cfg_dma_access dma_desc;
static uint64_t dma_reg_val_be;
static uint32_t start_bar;
static volatile uint32_t stop_flag;

__attribute__((aligned(16), naked)) static void trap_handler(void)
{
    asm volatile(
        "li   t0, (1 << 17)\n\t"
        "csrc mstatus, t0\n\t"
        "li   a0, 10\n\t"
        "tail exit_test\n\t");
}

static uint64_t make_pte(uintptr_t pa, uint64_t flags)
{
    return ((pa >> 12) << 10) | flags;
}

void secondary_main(unsigned long hartid)
{
    if (hartid != 1) {
        return;
    }
    barrier_wait(&start_bar, 2);
    while (!atomic_load_acquire(&smp_go)) {
    }
    while (!atomic_load_acquire(&stop_flag)) {
        *(volatile uint64_t *)FW_CFG_DMA_REG = dma_reg_val_be;
    }
}

int test_main(void)
{
    uintptr_t handler_addr = (uintptr_t)trap_handler;
    asm volatile(
        "csrrs  t0, 0x03f, x0\n\t"
        "YADDRW t0, t0, %0\n\t"
        "csrw   mtvec, t0\n\t"
        :: "r"(handler_addr) : "t0", "memory");

    volatile uint64_t *mtimecmp = (volatile uint64_t *)CLINT_MTIMECMP;
    mtimecmp[0] = ~0ULL;
    mtimecmp[1] = ~0ULL;

    /* Pre-allocate dma_page's CheriTagBlock before racing. */
    rvy_store_ddc_addr(&dma_page[0], (uintptr_t)&dma_page[0]);

    dma_desc.control_be = __builtin_bswap32(FW_CFG_CTL);
    dma_desc.length_be = __builtin_bswap32(16);
    dma_desc.address_be = __builtin_bswap64((uintptr_t)dma_page);
    dma_reg_val_be = __builtin_bswap64((uintptr_t)&dma_desc);

    l2_pt[1] = make_pte((uintptr_t)l1_pt, PTE_V);
    l1_pt[0] = make_pte((uintptr_t)l0_pt, PTE_V);
    l0_pt[0] = make_pte((uintptr_t)dma_page,
                        PTE_Y | PTE_D | PTE_A | PTE_W | PTE_R | PTE_V);
    l0_pt[1] = make_pte(FW_CFG_BASE, PTE_D | PTE_A | PTE_W | PTE_R | PTE_V);

    uint64_t satp = SATP_SV39 | ((uintptr_t)l2_pt >> 12);
    uint64_t menv = MENVCFG_Y;
    uint64_t pmpaddr = ~0ULL;
    uint64_t pmpcfg = 0x1fULL;
    asm volatile(
        "csrw pmpaddr0, %0\n\t"
        "csrw pmpcfg0, %1\n\t"
        "csrs 0x30a, %2\n\t"
        "csrw satp, %3\n\t"
        "sfence.vma\n\t"
        :: "r"(pmpaddr), "r"(pmpcfg), "r"(menv), "r"(satp) : "memory");

    barrier_wait(&start_bar, 2);

    uint64_t mprv_s = MSTATUS_MPRV | MSTATUS_MPP_S;
    uint64_t mpp_clear = MSTATUS_MPP | MSTATUS_MPRV;
    /* Warm TLB entries for both pages before releasing Hart 1. */
    asm volatile(
        "csrc mstatus, %0\n\t"
        "csrs mstatus, %1\n\t"
        "sh   zero, -1(%2)\n\t"
        "csrc mstatus, %0\n\t"
        :: "r"(mpp_clear), "r"(mprv_s), "r"(VA_MMIO)
        : "memory");

    atomic_store_release(&smp_go, 1);

    for (int i = 0; i < ITERS; i++) {
        asm volatile(
            "csrc mstatus, %0\n\t"
            "csrs mstatus, %1\n\t"
            "sh   zero, -1(%2)\n\t"
            "csrc mstatus, %0\n\t"
            :: "r"(mpp_clear), "r"(mprv_s), "r"(VA_MMIO)
            : "memory");
    }

    atomic_store_release(&stop_flag, 1);
    return 0;
}
