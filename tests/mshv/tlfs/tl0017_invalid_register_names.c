/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0017: Invalid register name status reporting.
 *
 * TLFS 6.0b section 7.10.2 specifies INVALID_PARAMETER for invalid GET
 * register names. Section 7.10.1 specifies the same status for SET.
 * Requires raw VP register hypercalls. No VP execution.
 * Use single element requests without requiring a particular Linux errno.
 */
#include <inttypes.h>
#include <string.h>

#include "mshv/mshv.h"

static test_result_t invalid_register_names(struct mshv_fixture *f)
{
    const uint32_t invalid[] = {UINT32_MAX, UINT32_C(0x7fffffff)};
    const struct hv_register_assoc control = {
        .name = MSHV_RSP, .value.reg64 = UINT64_C(0x12345000),
    };
    if (mshv_create_configured(f, MSHV_PARTITION_FLAGS_NONE, MSHV_TLFS_BASIC_FEATURES) != TEST_PASS ||
        mshv_set_registers(f->vp, 0, &control, 1) != TEST_PASS)
        return TEST_FAIL;
    for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        for (unsigned set = 0; set < 2; ++set) {
            struct {
                struct hv_vp_register_header header;
                struct hv_register_assoc reg;
            } input = {.reg.name = invalid[i]};
            union hv_register_value output;
            memset(&output, 0xa5, sizeof(output));
            struct mshv_root_hvcall args = {
                .code = set ? HVCALL_SET_VP_REGISTERS : HVCALL_GET_VP_REGISTERS,
                .reps = 1,
                .in_sz = set ? sizeof(input) : sizeof(input.header) + sizeof(input.reg.name),
                .out_sz = set ? 0 : sizeof(output),
                .in_ptr = (uintptr_t)&input,
                .out_ptr = set ? 0 : (uintptr_t)&output,
            };
            if (mshv_expect_hvcall(f->vp, &args, set ? "reject invalid SET name" : "reject invalid GET name",
                                   MSHV_HVCALL_REJECTED) != TEST_PASS)
                return TEST_FAIL;
            if (args.status != HV_STATUS_INVALID_PARAMETER)
                TFAIL("invalid register 0x%x code=0x%x: expected status=0x%x, actual=0x%x",
                      invalid[i], args.code, HV_STATUS_INVALID_PARAMETER, args.status);
            union hv_register_value actual;
            if (mshv_get_registers(f->vp, 0, &control.name, &actual, 1) != TEST_PASS)
                return TEST_FAIL;
            if (actual.reg64 != control.value.reg64 || actual.words[1] != 0)
                TFAIL("RSP after rejected register name: expected=0x%" PRIx64
                      ", actual high=0x%" PRIx64 " low=0x%" PRIx64,
                      control.value.reg64, actual.words[1], actual.reg64);
        }
    }
    return TEST_PASS;
}

REGISTER_MSHV_TEST(TL0017, invalid_register_names,
                   "Invalid register name status reporting",
                   TLFS_SPEC_V6_0B, "7.10.2");
