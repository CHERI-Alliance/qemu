# Note: This test script is AI-generated (prompted to generate deterministic
# MTTCG capability tag race reproducers).
#
# Deterministically exposes the split double-load in lr_c_impl() on untagged
# ivshmem RAM:
# - Stops CPU 0/TCG on entry to helper_lr_c_modedep() for UNTAGGED_BAR while
#   Hart 1 is parked on gdb_gate == 0 (slot is guaranteed to hold CAP_A).
# - Runs CPU 0/TCG through its first load_cap_from_memory_raw_tag_mmu_idx()
#   call (reading CAP_A into the reservation).
# - Releases Hart 1 via gdb_gate = 1 and steps it through its first SY
#   (writing CAP_B), then finishes helper_lr_c_modedep() on CPU 0/TCG (if
#   lr_c_impl() does a second load, dest_reg receives CAP_B).
# - Steps CPU 1/TCG through its second SY (restoring CAP_A), then releases
#   both harts so CPU 0/TCG's SC.Y runs against CAP_A. If LR.Y returned CAP_B
#   and SC.Y succeeds, the guest exits with status 1.

python
import cheri_gdb
import gdb

lr_sym = cheri_gdb.require_symbol("helper_lr_c_modedep")
load_sym = cheri_gdb.require_symbol("load_cap_from_memory_raw_tag_mmu_idx")
sy_sym = cheri_gdb.require_symbol("helper_store_cap_via_ddc")
syms = cheri_gdb.elf_symbols()
ram_base = syms["_start"]

lr_bp = cheri_gdb.ThreadBreakpoint(lr_sym, thread_name="CPU 0/TCG")
end

run

python
lr_bp.delete()
hart0 = cheri_gdb.find_vcpu(0)
hart1 = cheri_gdb.find_vcpu(1)
gate_host = cheri_gdb.ram_host_addr(syms["gdb_gate"], ram_base)

gdb.execute("set scheduler-locking on")

# Complete the first load inside helper_lr_c_modedep() (sees CAP_A).
cheri_gdb.run_helper_call(hart0, load_sym)

# Release Hart 1 and run its first SY (writes CAP_B).
cheri_gdb.write_u32(gate_host, 1)
cheri_gdb.run_helper_call(hart1, sy_sym)

# Finish helper_lr_c_modedep() on Hart 0 (second load sees CAP_B if buggy).
cheri_gdb.finish_until_caller(lr_sym, hart0)

# Hart 1's second SY restores CAP_A before Hart 0 executes SC.Y.
cheri_gdb.run_helper_call(hart1, sy_sym)

print("lr-untagged-double-load: injected A->B->A across LR.Y loads")
gdb.execute("set scheduler-locking off")
end

continue
quit $_exitcode
