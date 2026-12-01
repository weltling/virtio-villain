/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0010: Reserved NX page table flags.
 *
 * TLFS 6.0b section 9.4 requires reserved page table bits to report invalid
 * page table flags. NX is reserved at every level while EFER.NXE is clear.
 * Requires 4 KiB pages and x86-64 paging state access. No VP execution.
 */
#include "mshv/mshv.h"

static test_result_t check_reserved_flags(struct mshv_fixture *f, struct mshv_paging_fixture *tables)
{
    const uint64_t flags = HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_READ;
    if (mshv_check_translation(f, MSHV_GVA_VIRTUAL_BASE, flags, HV_TRANSLATE_GVA_SUCCESS,
                               MSHV_GVA_GUEST_BASE + 4 * MSHV_HV_PAGE_SIZE) != TEST_PASS)
        return TEST_FAIL;
    for (unsigned level = 0; level < MSHV_GVA_LEVELS; ++level) {
        mshv_reset_page_tables(tables);
        *tables->walk[level] |= MSHV_PTE_NX;
        if (mshv_check_translation(f, MSHV_GVA_VIRTUAL_BASE, flags,
                                   HV_TRANSLATE_GVA_INVALID_PAGE_TABLE_FLAGS, 0) != TEST_PASS)
            return TEST_FAIL;
    }
    return TEST_PASS;
}

static test_result_t reserved_page_flags(struct mshv_fixture *f)
{
    struct mshv_paging_fixture tables;
    if (mshv_create_paging_fixture(f, &tables, 1U << MSHV_SET_MEM_BIT_WRITABLE) != TEST_PASS)
        return TEST_FAIL;
    test_result_t result = check_reserved_flags(f, &tables);
    if (mshv_release_page_tables(f, &tables) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_MSHV_TEST(TL0010, reserved_page_flags,
                   "Reserved NX page table flags",
                   TLFS_SPEC_V6_0B, "9.4");
