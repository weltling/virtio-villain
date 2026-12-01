/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0018: Initial child hypervisor system identity.
 *
 * TLFS 6.0b section 2.4 requires CPUID 0x40000002 to be zero before the
 * guest OS identity is set. Section 2.6 defines its initial zero state.
 * Requires child Hv#1 CPUID and guest OS identity register access.
 * MSHV register access verifies the precondition without executing a guest MSR.
 * No guest OS identity write or VP execution.
 */
#include <inttypes.h>

#include "mshv/mshv.h"

static test_result_t initial_system_identity(struct mshv_fixture *f)
{
    struct mshv_get_vp_cpuid_values cpuid;
    const uint32_t name = MSHV_GUEST_OS_ID;
    union hv_register_value identity;
    if (mshv_create_configured(f, MSHV_PARTITION_FLAGS_NONE,
                               MSHV_TLFS_BASIC_FEATURES | MSHV_HV_FEATURE_HYPERCALL_REGS) != TEST_PASS ||
        mshv_get_registers(f->vp, 0, &name, &identity, 1) != TEST_PASS)
        return TEST_FAIL;
    if (identity.reg64 != 0)
        TFAIL("initial child guest OS identity: expected zero, actual=0x%" PRIx64, identity.reg64);
    printf("mshv-child guest_os_id=0x%" PRIx64 "\n", identity.reg64);
    if (mshv_query_cpuid(f, HYPERV_CPUID_SYSTEM_IDENTITY, &cpuid) != TEST_PASS)
        return TEST_FAIL;
    if (cpuid.eax || cpuid.ebx || cpuid.ecx || cpuid.edx)
        TFAIL("initial child system identity: expected zero, actual EAX=0x%x EBX=0x%x ECX=0x%x EDX=0x%x",
              cpuid.eax, cpuid.ebx, cpuid.ecx, cpuid.edx);
    return TEST_PASS;
}

REGISTER_MSHV_TEST(TL0018, initial_system_identity,
                   "Initial child hypervisor system identity",
                   TLFS_SPEC_V6_0B, "2.4");
