/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0015: Reserved segment attribute bit validation.
 *
 * TLFS 6.0b section 7.10.1 requires reserved register bits to be zero.
 * Section 7.9 identifies segment attribute bits 8 through 11 as reserved.
 * Requires x86-64 segment register access. No VP execution.
 * Each rejected write contains one register. No batch rollback is assumed.
 * Expected failure while reserved segment attribute bits are accepted.
 */
#include "mshv/mshv.h"

static test_result_t segment_reserved_bits(struct mshv_fixture *f)
{
    const uint32_t names[] = {MSHV_ES, MSHV_CS, MSHV_SS, MSHV_DS, MSHV_FS, MSHV_GS};
    if (mshv_create_configured(f, MSHV_PARTITION_FLAGS_NONE, MSHV_TLFS_BASIC_FEATURES) != TEST_PASS)
        return TEST_FAIL;
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
        const struct hv_register_assoc valid = {.name = names[i], .value.segment = {
            .base = UINT64_C(0x10000) + i * 0x1000,
            .limit = UINT32_MAX,
            .selector = (i + 1) * 8,
            .attributes = names[i] == MSHV_CS ? 0xc09b : 0xc093,
        }};
        if (mshv_set_registers(f->vp, 0, &valid, 1) != TEST_PASS)
            return TEST_FAIL;
        union hv_register_value actual;
        if (mshv_get_registers(f->vp, 0, &names[i], &actual, 1) != TEST_PASS ||
            mshv_check_segment_value(names[i], &valid.value.segment, &actual.segment) != TEST_PASS)
            return TEST_FAIL;
        for (unsigned bit = 8; bit < 12; ++bit) {
            struct hv_register_assoc invalid = valid;
            invalid.value.segment.attributes |= UINT16_C(1) << bit;
            if (mshv_reject_register_write(f->vp, 0, &invalid) != TEST_PASS ||
                mshv_get_registers(f->vp, 0, &names[i], &actual, 1) != TEST_PASS ||
                mshv_check_segment_value(names[i], &valid.value.segment, &actual.segment) != TEST_PASS)
                return TEST_FAIL;
        }
    }
    return TEST_PASS;
}

REGISTER_MSHV_TEST_XFAIL(TL0015, segment_reserved_bits,
                   "Reserved segment attribute bit restrictions",
                   TLFS_SPEC_V6_0B, "7.10.1");
