# Note: This test is fully AI-generated (prompted to generate adversarial
# regression tests exposing MTTCG capability tag memory bugs).
#
# Rule: Dummy tag lock lookup (cheri_tag_block_dummy() or legacy
# get_dummy_locks()) indexes dummy_tag_table strictly by the page offset so
# virtual aliases of the same physical capability granule share one lock while
# adjacent capability granules in a page map to distinct locks.

set direct-call-timeout 10

break main
run

python
import cheri_gdb
import gdb

lookup_sym = cheri_gdb.require_symbol("cheri_tag_block_dummy",
                                      "get_dummy_locks")

if lookup_sym == "cheri_tag_block_dummy":
    def dummy_block(vaddr):
        ptr = int(gdb.parse_and_eval(
            f"(uintptr_t){lookup_sym}(0x{vaddr:x}ULL)"
        )) & ((1 << 64) - 1)
        if ptr == 0:
            cheri_gdb.fail(f"{lookup_sym}(0x{vaddr:x}) returned NULL")
        return ptr

    blk_a = dummy_block(0x1100)
    blk_a_off = dummy_block(0x1108)
    blk_b = dummy_block(0x1110)
    blk_alias = dummy_block(0x2108)
    blk_hi = dummy_block(0x7fffffff8)
    blk_hi_alias = dummy_block(0xff8)

    if blk_a != blk_a_off:
        cheri_gdb.fail("same capability granule mapped to different locks")
    if blk_a == blk_b:
        cheri_gdb.fail("adjacent capability granules collided on one lock")
    if blk_a_off != blk_alias:
        cheri_gdb.fail("virtual aliases 0x1108 and 0x2108 got different locks")
    if blk_hi != blk_hi_alias:
        cheri_gdb.fail("virtual aliases 0x7fffffff8 and 0xff8 diverged")

    print(f"PASS: {lookup_sym}() mapped all aliases consistently")
else:
    free_sym = cheri_gdb.require_symbol("cheri_tag_free_lock",
                                        "cheri_tag_writer_release")

    TAG_LOCK_NONE = (1 << 64) - 1
    pair_buf = int(gdb.parse_and_eval("(uintptr_t)malloc(2 * sizeof(void *))"))

    def read_ptr(addr):
        val = int(gdb.parse_and_eval(f"*(uintptr_t *)0x{addr:x}"))
        return val & ((1 << 64) - 1)

    def write_ptr(addr, val):
        gdb.execute(f"set var *(uintptr_t *)0x{addr:x} = 0x{val:x}ULL")

    def is_locked(lock_addr):
        try:
            expr = f"((CheriTagBlock *)0x{lock_addr:x})->seqlock"
            seq = int(gdb.parse_and_eval(expr))
        except gdb.error as exc:
            cheri_gdb.fail(f"CheriTagBlock.seqlock unavailable ({exc})")
        return (seq & 1) != 0

    def check_dummy_pair(vaddr):
        write_ptr(pair_buf, TAG_LOCK_NONE)
        write_ptr(pair_buf + 8, TAG_LOCK_NONE)
        gdb.execute(f"call (void){lookup_sym}(0x{vaddr:x}ULL, "
                    f"(void **)0x{pair_buf:x}, (void **)0x{pair_buf + 8:x})")
        low = read_ptr(pair_buf)
        high = read_ptr(pair_buf + 8)
        if (low in (0, TAG_LOCK_NONE)) and (high in (0, TAG_LOCK_NONE)):
            cheri_gdb.fail(f"get_dummy_locks(0x{vaddr:x}) took no lock")
        for ptr in (low, high):
            if ptr not in (0, TAG_LOCK_NONE) and not is_locked(ptr):
                cheri_gdb.fail(f"lock 0x{ptr:x} not write-locked")
        gdb.execute(f"call (void){free_sym}((void *)0x{low:x})")
        gdb.execute(f"call (void){free_sym}((void *)0x{high:x})")
        for ptr in (low, high):
            if ptr not in (0, TAG_LOCK_NONE) and is_locked(ptr):
                cheri_gdb.fail(f"lock 0x{ptr:x} still locked after release")
        return low, high

    low1, high1 = check_dummy_pair(0x1108)
    if (low1 in (0, TAG_LOCK_NONE) or high1 in (0, TAG_LOCK_NONE) or
            low1 == high1):
        cheri_gdb.fail("expected two distinct dummy locks for 0x1108")

    low2, high2 = check_dummy_pair(0x2108)
    if (low1, high1) != (low2, high2):
        cheri_gdb.fail("virtual aliases 0x1108 and 0x2108 got different locks")

    check_dummy_pair(0x7fffffff8)
    print("PASS: get_dummy_locks() handled all pairs")

gdb.execute("delete")
end

continue
quit $_exitcode
