/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0008: Accessed and dirty page table bit updates.
 *
 * TLFS 6.0b section 9.4 defines page table bit updates. Dirty requires both
 * the update flag and write validation.
 * Requires writable 4 KiB page tables and x86-64 paging state access.
 * Reset the tables before each interface and access. No VP execution.
 */
#include <inttypes.h>

#include "mshv/mshv.h"

static test_result_t check_table_bits(struct mshv_fixture *f, struct mshv_paging_fixture *tables)
{
    const uint64_t accesses[] = {
        HV_TRANSLATE_GVA_VALIDATE_READ,
        HV_TRANSLATE_GVA_VALIDATE_WRITE,
        HV_TRANSLATE_GVA_VALIDATE_READ | HV_TRANSLATE_GVA_SET_PAGE_TABLE_BITS,
        HV_TRANSLATE_GVA_VALIDATE_WRITE | HV_TRANSLATE_GVA_SET_PAGE_TABLE_BITS,
        HV_TRANSLATE_GVA_VALIDATE_READ | HV_TRANSLATE_GVA_VALIDATE_WRITE |
        HV_TRANSLATE_GVA_SET_PAGE_TABLE_BITS,
    };
    for (enum mshv_translation_path path = MSHV_TRANSLATE_HVCALL; path < MSHV_TRANSLATE_PATH_COUNT; ++path) {
        for (unsigned i = 0; i < sizeof(accesses) / sizeof(accesses[0]); ++i) {
            mshv_reset_page_tables(tables);
            uint64_t flags = HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | accesses[i];
            if (mshv_expect_translation(f, path, MSHV_GVA_VIRTUAL_BASE + 0x123, flags,
                                        HV_TRANSLATE_GVA_SUCCESS,
                                        MSHV_GVA_GUEST_BASE + 4 * MSHV_HV_PAGE_SIZE + 0x123) != TEST_PASS)
                return TEST_FAIL;
            for (unsigned level = 0; level < MSHV_GVA_LEVELS; ++level) {
                uint64_t mask = MSHV_PTE_ACCESSED | (level == MSHV_GVA_LEVELS - 1 ? MSHV_PTE_DIRTY : 0);
                uint64_t expected = 0;
                if (flags & HV_TRANSLATE_GVA_SET_PAGE_TABLE_BITS) {
                    expected = MSHV_PTE_ACCESSED;
                    if (level == MSHV_GVA_LEVELS - 1 && (flags & HV_TRANSLATE_GVA_VALIDATE_WRITE))
                        expected |= MSHV_PTE_DIRTY;
                }
                const volatile uint64_t *entry = tables->walk[level];
                uint64_t actual = *entry & mask;
                if (actual != expected)
                    TFAIL("page table bits path=%u flags=0x%" PRIx64 " level=%u: expected=0x%"
                          PRIx64 ", actual=0x%" PRIx64, (unsigned)path, flags, level, expected, actual);
            }
        }
    }
    return TEST_PASS;
}

static test_result_t page_table_bits(struct mshv_fixture *f)
{
    struct mshv_paging_fixture tables;
    if (mshv_create_paging_fixture(f, &tables, 1U << MSHV_SET_MEM_BIT_WRITABLE) != TEST_PASS)
        return TEST_FAIL;
    test_result_t result = check_table_bits(f, &tables);
    if (mshv_release_page_tables(f, &tables) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_MSHV_TEST(TL0008, page_table_bits,
                   "Accessed and dirty page table bit updates",
                   TLFS_SPEC_V6_0B, "9.4");
