/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0009: Execute validation and NX page permissions.
 *
 * TLFS 6.0b section 9.4 requires execute violations to report privilege
 * violation. NX does not prevent reads.
 * Requires child NX support and executable GPA mappings. No VP execution.
 */
#include "mshv/mshv.h"

static test_result_t check_execute(struct mshv_fixture *f, struct mshv_paging_fixture *tables)
{
    struct mshv_get_vp_cpuid_values cpuid;
    if (mshv_query_cpuid(f, MSHV_X86_CPUID_EXTENDED_MAX, &cpuid) != TEST_PASS)
        return TEST_FAIL;
    if (cpuid.eax < MSHV_X86_CPUID_EXTENDED_FEATURES)
        TSKIP("requires child extended CPUID features, actual maximum=0x%x", cpuid.eax);
    if (mshv_query_cpuid(f, MSHV_X86_CPUID_EXTENDED_FEATURES, &cpuid) != TEST_PASS)
        return TEST_FAIL;
    if (!(cpuid.edx & MSHV_X86_CPUID_NX))
        TSKIP("requires child NX support, actual extended CPUID EDX=0x%x", cpuid.edx);
    const struct hv_register_assoc efer = {
        .name = MSHV_EFER, .value.reg64 = UINT64_C(0x500) | MSHV_X64_EFER_NXE,
    };
    if (mshv_set_registers(f->vp, 0, &efer, 1) != TEST_PASS)
        return TEST_FAIL;
    const uint64_t executable_gva = MSHV_GVA_VIRTUAL_BASE + 0x123;
    const uint64_t executable_gpa = MSHV_GVA_GUEST_BASE + 4 * MSHV_HV_PAGE_SIZE + 0x123;
    const uint64_t nx_gva = executable_gva + MSHV_HV_PAGE_SIZE;
    const uint64_t nx_gpa = executable_gpa + MSHV_HV_PAGE_SIZE;
    if (mshv_check_translation(f, executable_gva,
                               HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_EXECUTE,
                               HV_TRANSLATE_GVA_SUCCESS, executable_gpa) != TEST_PASS ||
        mshv_check_translation(f, executable_gva,
                               HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_READ |
                               HV_TRANSLATE_GVA_VALIDATE_WRITE | HV_TRANSLATE_GVA_VALIDATE_EXECUTE,
                               HV_TRANSLATE_GVA_SUCCESS, executable_gpa) != TEST_PASS)
        return TEST_FAIL;
    tables->walk[3][1] |= MSHV_PTE_NX;
    if (mshv_check_translation(f, nx_gva,
                               HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_READ,
                               HV_TRANSLATE_GVA_SUCCESS, nx_gpa) != TEST_PASS ||
        mshv_check_translation(f, nx_gva,
                               HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_EXECUTE,
                               HV_TRANSLATE_GVA_PRIVILEGE_VIOLATION, 0) != TEST_PASS ||
        mshv_check_translation(f, nx_gva,
                               HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_READ |
                               HV_TRANSLATE_GVA_VALIDATE_EXECUTE,
                               HV_TRANSLATE_GVA_PRIVILEGE_VIOLATION, 0) != TEST_PASS)
        return TEST_FAIL;
    *tables->walk[2] |= MSHV_PTE_NX;
    if (mshv_check_translation(f, executable_gva,
                               HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_READ,
                               HV_TRANSLATE_GVA_SUCCESS, executable_gpa) != TEST_PASS ||
        mshv_check_translation(f, executable_gva,
                               HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_EXECUTE,
                               HV_TRANSLATE_GVA_PRIVILEGE_VIOLATION, 0) != TEST_PASS)
        return TEST_FAIL;
    return TEST_PASS;
}

static test_result_t execute_permissions(struct mshv_fixture *f)
{
    struct mshv_paging_fixture tables;
    uint8_t flags = (1U << MSHV_SET_MEM_BIT_WRITABLE) | (1U << MSHV_SET_MEM_BIT_EXECUTABLE);
    if (mshv_create_paging_fixture(f, &tables, flags) != TEST_PASS)
        return TEST_FAIL;
    test_result_t result = check_execute(f, &tables);
    if (mshv_release_page_tables(f, &tables) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_MSHV_TEST(TL0009, execute_permissions,
                   "Execute validation and NX page permissions",
                   TLFS_SPEC_V6_0B, "9.4");
