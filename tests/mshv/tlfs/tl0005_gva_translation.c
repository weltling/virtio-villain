/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0005: Address translation and page permission results.
 *
 * TLFS 6.0b section 9.4 defines address translation. Section 9.3 defines
 * read and write validation flags and translation result codes.
 * MSHV additionally supplies explicit supervisor access context.
 * Requires 4 KiB pages and x86-64 paging state access. No VP execution.
 */
#include "mshv/mshv.h"

static test_result_t check_page_tables(struct mshv_fixture *f)
{
    const struct {
        uint64_t offset;
        uint64_t access;
        enum hv_translate_gva_result_code result;
    } cases[] = {
        {0, HV_TRANSLATE_GVA_VALIDATE_READ, HV_TRANSLATE_GVA_SUCCESS},
        {0x321, HV_TRANSLATE_GVA_VALIDATE_READ, HV_TRANSLATE_GVA_SUCCESS},
        {MSHV_GVA_PAGE_MASK, HV_TRANSLATE_GVA_VALIDATE_READ, HV_TRANSLATE_GVA_SUCCESS},
        {0x7d5, HV_TRANSLATE_GVA_VALIDATE_WRITE, HV_TRANSLATE_GVA_SUCCESS},
        {MSHV_HV_PAGE_SIZE + 0x345, HV_TRANSLATE_GVA_VALIDATE_READ, HV_TRANSLATE_GVA_SUCCESS},
        {MSHV_HV_PAGE_SIZE + 0x345, HV_TRANSLATE_GVA_VALIDATE_WRITE,
         HV_TRANSLATE_GVA_PRIVILEGE_VIOLATION},
        {2 * MSHV_HV_PAGE_SIZE + 0xabc, HV_TRANSLATE_GVA_VALIDATE_READ,
         HV_TRANSLATE_GVA_PAGE_NOT_PRESENT},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        if (mshv_check_translation(f, MSHV_GVA_VIRTUAL_BASE + cases[i].offset,
                                   HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | cases[i].access,
                                   cases[i].result, MSHV_GVA_GUEST_BASE + 4 * MSHV_HV_PAGE_SIZE +
                                   cases[i].offset) != TEST_PASS)
            return TEST_FAIL;
    }
    return TEST_PASS;
}

static test_result_t gva_translation(struct mshv_fixture *f)
{
    struct mshv_paging_fixture tables;
    if (mshv_create_paging_fixture(f, &tables, 1U << MSHV_SET_MEM_BIT_WRITABLE) != TEST_PASS)
        return TEST_FAIL;
    test_result_t result = check_page_tables(f);
    if (mshv_release_page_tables(f, &tables) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_MSHV_TEST(TL0005, gva_translation,
                   "Address translation and page permission results",
                   TLFS_SPEC_V6_0B, "9.4");
