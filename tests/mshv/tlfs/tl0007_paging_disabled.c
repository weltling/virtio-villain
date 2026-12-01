/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0007: Identity translation with paging disabled.
 *
 * TLFS 6.0b section 9.4 guarantees translation success without consulting
 * page tables when CR0.PG is clear.
 * Requires VP CR0 and CR3 access. No guest memory mapping or VP execution.
 */
#include "mshv/mshv.h"

static test_result_t paging_disabled(struct mshv_fixture *f)
{
    if (mshv_create_configured(f, MSHV_PARTITION_FLAGS_NONE, MSHV_TLFS_BASIC_FEATURES) != TEST_PASS)
        return TEST_FAIL;
    const struct hv_register_assoc mode[] = {
        {.name = MSHV_CR0, .value.reg64 = UINT64_C(0x10033)},
        {.name = MSHV_CR3, .value.reg64 = MSHV_GVA_GUEST_BASE},
    };
    if (mshv_set_registers(f->vp, 0, mode, sizeof(mode) / sizeof(mode[0])) != TEST_PASS)
        return TEST_FAIL;
    const struct {
        uint64_t gva;
        uint64_t access;
    } cases[] = {
        {0, HV_TRANSLATE_GVA_VALIDATE_READ},
        {0x321, HV_TRANSLATE_GVA_VALIDATE_WRITE},
        {MSHV_GVA_VIRTUAL_BASE + MSHV_GVA_PAGE_MASK, HV_TRANSLATE_GVA_VALIDATE_EXECUTE},
        {0x12345037, HV_TRANSLATE_GVA_VALIDATE_READ | HV_TRANSLATE_GVA_VALIDATE_WRITE |
                     HV_TRANSLATE_GVA_VALIDATE_EXECUTE},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        if (mshv_check_translation(f, cases[i].gva,
                                   HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | cases[i].access,
                                   HV_TRANSLATE_GVA_SUCCESS, cases[i].gva) != TEST_PASS)
            return TEST_FAIL;
    }
    return TEST_PASS;
}

REGISTER_MSHV_TEST(TL0007, paging_disabled,
                   "Identity translation with paging disabled",
                   TLFS_SPEC_V6_0B, "9.4");
