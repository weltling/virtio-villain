/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0016: Legacy segment limit granularity.
 *
 * TLFS 6.0b section 7.9 requires the low 12 limit bits to be ones when
 * granularity is enabled for a legacy code or data segment.
 * Section 7.10.1 defines register value validation.
 * Requires legacy segment and mode register access. No VP execution.
 * Each invalid write contains one register.
 */
#include "mshv/mshv.h"

static test_result_t segment_limits(struct mshv_fixture *f)
{
    const uint32_t names[] = {MSHV_CS, MSHV_DS};
    const struct hv_register_assoc mode[] = {
        {.name = MSHV_CR0, .value.reg64 = UINT64_C(0x10033)},
        {.name = MSHV_EFER, .value.reg64 = 0},
    };
    if (mshv_create_configured(f, MSHV_PARTITION_FLAGS_NONE, MSHV_TLFS_BASIC_FEATURES) != TEST_PASS ||
        mshv_set_registers(f->vp, 0, mode, sizeof(mode) / sizeof(mode[0])) != TEST_PASS)
        return TEST_FAIL;
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        struct hv_register_assoc valid = {.name = names[i], .value.segment = {
            .base = UINT64_C(0x20000) + i * 0x1000,
            .limit = UINT32_C(0xabcde),
            .selector = (i + 1) * 8,
            .attributes = names[i] == MSHV_CS ? 0x409b : 0x4093,
        }};
        union hv_register_value actual;
        if (mshv_set_registers(f->vp, 0, &valid, 1) != TEST_PASS ||
            mshv_get_registers(f->vp, 0, &names[i], &actual, 1) != TEST_PASS ||
            mshv_check_segment_value(names[i], &valid.value.segment, &actual.segment) != TEST_PASS)
            return TEST_FAIL;
        valid.value.segment.limit = UINT32_C(0x12345fff);
        valid.value.segment.attributes |= MSHV_SEGMENT_GRANULARITY;
        if (mshv_set_registers(f->vp, 0, &valid, 1) != TEST_PASS ||
            mshv_get_registers(f->vp, 0, &names[i], &actual, 1) != TEST_PASS ||
            mshv_check_segment_value(names[i], &valid.value.segment, &actual.segment) != TEST_PASS)
            return TEST_FAIL;
        for (unsigned bit = 0; bit < 12; ++bit) {
            struct hv_register_assoc invalid = valid;
            invalid.value.segment.limit &= ~(UINT32_C(1) << bit);
            if (mshv_reject_register_write(f->vp, 0, &invalid) != TEST_PASS ||
                mshv_get_registers(f->vp, 0, &names[i], &actual, 1) != TEST_PASS ||
                mshv_check_segment_value(names[i], &valid.value.segment, &actual.segment) != TEST_PASS)
                return TEST_FAIL;
        }
    }
    return TEST_PASS;
}

REGISTER_MSHV_TEST(TL0016, segment_limits,
                   "Legacy segment limit granularity",
                   TLFS_SPEC_V6_0B, "7.9");
