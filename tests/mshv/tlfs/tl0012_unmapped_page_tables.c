/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0012: Unmapped page table GPA fault reporting.
 *
 * TLFS 6.0b section 9.4 requires an inaccessible table page to report GPA
 * unmapped and return the GPA of that page.
 * Requires 4 KiB pages and x86-64 paging state access. No VP execution.
 * Use the raw hypercall because the MSHV compatibility ioctl hides GPA faults.
 * Expected failure while nested Hyper-V returns zero for the faulting GPA page.
 */
#include "mshv/mshv.h"

static test_result_t check_unmapped_tables(struct mshv_fixture *f,
                                          struct mshv_paging_fixture *tables)
{
    const uint64_t unmapped_gpa = MSHV_GVA_GUEST_BASE + MSHV_GVA_PAGES * MSHV_HV_PAGE_SIZE;
    const uint64_t flags = HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_READ;
    if (mshv_expect_translation(f, MSHV_TRANSLATE_HVCALL, MSHV_GVA_VIRTUAL_BASE + 0x321, flags,
                                HV_TRANSLATE_GVA_SUCCESS,
                                MSHV_GVA_GUEST_BASE + 4 * MSHV_HV_PAGE_SIZE + 0x321) != TEST_PASS)
        return TEST_FAIL;
    test_result_t result = TEST_PASS;
    for (unsigned level = 0; level < MSHV_GVA_LEVELS; ++level) {
        mshv_reset_page_tables(tables);
        const struct hv_register_assoc cr3 = {
            .name = MSHV_CR3, .value.reg64 = level == 0 ? unmapped_gpa : MSHV_GVA_GUEST_BASE,
        };
        if (mshv_set_registers(f->vp, 0, &cr3, 1) != TEST_PASS)
            return TEST_FAIL;
        if (level)
            *tables->walk[level - 1] = unmapped_gpa | MSHV_PTE_PRESENT | MSHV_PTE_WRITABLE;
        printf("mshv-unmapped-page-table level=%u\n", level);
        if (mshv_expect_translation(f, MSHV_TRANSLATE_HVCALL, MSHV_GVA_VIRTUAL_BASE + 0x321, flags,
                                    HV_TRANSLATE_GVA_GPA_UNMAPPED, unmapped_gpa) != TEST_PASS)
            result = TEST_FAIL;
    }
    return result;
}

static test_result_t unmapped_page_tables(struct mshv_fixture *f)
{
    struct mshv_paging_fixture tables;
    if (mshv_create_paging_fixture(f, &tables, 1U << MSHV_SET_MEM_BIT_WRITABLE) != TEST_PASS)
        return TEST_FAIL;
    test_result_t result = check_unmapped_tables(f, &tables);
    if (mshv_release_page_tables(f, &tables) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_MSHV_TEST_XFAIL(TL0012, unmapped_page_tables,
                   "Unmapped page table GPA fault reporting",
                   TLFS_SPEC_V6_0B, "9.4");
