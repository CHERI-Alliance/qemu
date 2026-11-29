# Note: This test script is AI-generated (prompted to generate deterministic
# MTTCG capability tag race reproducers).
#
# Deterministically forces the Real -> BQL vs BQL -> Real AB-BA deadlock:
# - Stops CPU 0/TCG on entry to io_writex() (before qemu_mutex_lock_iothread)
#   during a cross-page unaligned store straddling dma_page and CLINT mtimecmp.
# - If dma_page's CheriTagBlock is write-locked on entry to io_writex(), holds
#   CPU 0/TCG there, switches to CPU 1/TCG with scheduler-locking on until it
#   enters fw_cfg_dma_transfer() (which already holds BQL and is about to lock
#   dma_page's CheriTagBlock), then releases both harts so the AB-BA deadlock
#   triggers immediately.

python
import cheri_gdb
import gdb

io_sym = cheri_gdb.require_symbol("io_writex")
dma_sym = cheri_gdb.require_symbol("fw_cfg_dma_transfer")
syms = cheri_gdb.elf_symbols()
ram_base = syms["_start"]
page_idx = (syms["dma_page"] - ram_base) // 4096


def hart0_in_cross_mmio():
    smp_go_host = cheri_gdb.ram_host_addr(syms["smp_go"], ram_base)
    return cheri_gdb.read_u32(smp_go_host) == 1


io_bp = cheri_gdb.ThreadBreakpoint(io_sym, thread_name="CPU 0/TCG",
                                   cond_fn=hart0_in_cross_mmio)
end

run

python
io_bp.delete()
hart0 = cheri_gdb.find_vcpu(0)
hart1 = cheri_gdb.find_vcpu(1)
ptr, blk = cheri_gdb.get_tagblock(page_idx)
if ptr == 0:
    cheri_gdb.fail("dma_page CheriTagBlock was not allocated")

if (int(blk["seqlock"]) & 1) != 0:
    print("mmio-bql-deadlock: CPU 0 entered io_writex() holding tag lock; "
          "stepping CPU 1 into fw_cfg_dma_transfer() (holding BQL)")
    gdb.execute("set scheduler-locking on")
    hart1.switch()
    dma_bp = cheri_gdb.ThreadBreakpoint(dma_sym, thread_name="CPU 1/TCG")
    gdb.execute("continue")
    dma_bp.delete()
    print("mmio-bql-deadlock: releasing both harts into Real<->BQL AB-BA")
    gdb.execute("set scheduler-locking off")
else:
    print("mmio-bql-deadlock: io_writex() entered without holding tag lock")
end

continue
quit $_exitcode
