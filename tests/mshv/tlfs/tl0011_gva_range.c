/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0011: GVA range validation in four level paging.
 *
 * TLFS 6.0b section 9.4 requires a GVA beyond the paging range to report
 * page not present. Valid low and high canonical aliases remain mapped.
 * Requires 4 KiB pages and x86-64 paging state access. No VP execution.
 */
#include "mshv/mshv.h"

static test_result_t check_gva_range(struct mshv_fixture *f, struct mshv_paging_fixture *tables)
{
    tables->memory[256] = *tables->walk[0];
    const struct {
        uint64_t gva;
        enum hv_translate_gva_result_code result;
    } cases[] = {
        {MSHV_GVA_VIRTUAL_BASE + 0x123, HV_TRANSLATE_GVA_SUCCESS},
        {UINT64_C(0xffff800000200123), HV_TRANSLATE_GVA_SUCCESS},
        {UINT64_C(0x0001000000200123), HV_TRANSLATE_GVA_PAGE_NOT_PRESENT},
        {UINT64_C(0x0000800000200123), HV_TRANSLATE_GVA_PAGE_NOT_PRESENT},
        {UINT64_C(0xffff000000200123), HV_TRANSLATE_GVA_PAGE_NOT_PRESENT},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        if (mshv_check_translation(f, cases[i].gva,
                                   HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_READ,
                                   cases[i].result,
                                   MSHV_GVA_GUEST_BASE + 4 * MSHV_HV_PAGE_SIZE + 0x123) != TEST_PASS)
            return TEST_FAIL;
    }
    return TEST_PASS;
}

static test_result_t gva_range(struct mshv_fixture *f)
{
    struct mshv_paging_fixture tables;
    if (mshv_create_paging_fixture(f, &tables, 1U << MSHV_SET_MEM_BIT_WRITABLE) != TEST_PASS)
        return TEST_FAIL;
    test_result_t result = check_gva_range(f, &tables);
    if (mshv_release_page_tables(f, &tables) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_MSHV_TEST(TL0011, gva_range,
                   "GVA range validation in four level paging",
                   TLFS_SPEC_V6_0B, "9.4");
