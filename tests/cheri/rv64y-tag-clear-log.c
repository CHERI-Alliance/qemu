/*
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Virtual stores that clear a capability tag must log "Cap Tag Write
 * [vaddr/ramaddr] 1 -> 0" under -d instr across all virtual store paths:
 * - Single-capability scalar store (fastcap resolve + cheri_tag_txn_clear_tags)
 * - Untagged capability store (resolve_cap + cheri_tag_txn_clear_tag)
 * - Unaligned scalar store spanning two 64 KiB tag blocks (slow resolve +
 *   multi-span cheri_tag_txn_clear_tags)
 *
 * Note: This test was AI-generated for the tests/cheri regression suite.
 * Exit status: 0 pass, 1 scalar store did not clear tag, 2 untagged SY did
 * not clear tag, 3 cross-block unaligned store did not clear both tags.
 */
#include "rvy.h"

#define DATA_SLOT    0x80410000UL
#define NULLCAP_SLOT 0x80410100UL
#define SPAN_SLOT0   0x8041fff0UL
#define SPAN_SLOT1   0x80420000UL
#define SPAN_STORE   0x8041fffcUL

int test_main(void)
{
    void *data_ptr = (void *)DATA_SLOT;
    void *nullcap_ptr = (void *)NULLCAP_SLOT;
    void *span0_ptr = (void *)SPAN_SLOT0;
    void *span1_ptr = (void *)SPAN_SLOT1;

    /* Single-capability scalar store clearing an existing tag. */
    rvy_store_ddc_addr(data_ptr, DATA_SLOT);
    *(volatile uint64_t *)data_ptr = 0;
    check(!rvy_load_cap_tag(data_ptr, NULL), 1);

    /* Untagged capability store clearing an existing tag. */
    rvy_store_ddc_addr(nullcap_ptr, NULLCAP_SLOT);
    rvy_store_null_cap(nullcap_ptr);
    check(!rvy_load_cap_tag(nullcap_ptr, NULL), 2);

    /* Unaligned 8-byte store crossing a page and 64 KiB tag-block boundary. */
    rvy_store_ddc_addr(span0_ptr, SPAN_SLOT0);
    rvy_store_ddc_addr(span1_ptr, SPAN_SLOT1);
    asm volatile("sd zero, 0(%0)" :: "r"((void *)SPAN_STORE) : "memory");
    check(!rvy_load_cap_tag(span0_ptr, NULL) &&
          !rvy_load_cap_tag(span1_ptr, NULL), 3);

    return 0;
}
