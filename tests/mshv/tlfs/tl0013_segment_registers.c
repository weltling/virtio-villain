/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0013: Segment register field preservation.
 *
 * TLFS 6.0b section 7.9 defines segment base, limit, selector and attributes.
 * Sections 7.10.1 and 7.10.2 support these registers through SET and GET.
 * Requires x86-64 segment and long mode register access. No VP execution.
 * Compare defined attribute bits only.
 */
#include <string.h>

#include "mshv/mshv.h"

static test_result_t segment_registers(struct mshv_fixture *f)
{
    const uint32_t names[] = {MSHV_ES, MSHV_CS, MSHV_SS, MSHV_DS, MSHV_FS, MSHV_GS};
    enum { COUNT = sizeof(names) / sizeof(names[0]) };
    struct hv_register_assoc regs[COUNT] = {0};
    union hv_register_value expected[COUNT], actual[COUNT];
    struct mshv_vp_registers args = {.count = COUNT, .regs = regs};

    if (mshv_create_configured(f, MSHV_PARTITION_FLAGS_NONE, MSHV_TLFS_BASIC_FEATURES) != TEST_PASS ||
        mshv_set_long_mode(f, 0) != TEST_PASS)
        return TEST_FAIL;
    for (unsigned cycle = 0; cycle < 2; ++cycle) {
        for (unsigned i = 0; i < COUNT; ++i) {
            uint64_t base = UINT64_C(0x100000) + cycle * 0x100000 + i * 0x10000;
            if (names[i] == MSHV_FS || names[i] == MSHV_GS)
                base = (cycle ? UINT64_C(0xffff800012340000) : UINT64_C(0x1234500000)) + i * 0x1000;
            expected[i] = (union hv_register_value){.segment = {
                .base = base,
                .limit = UINT32_C(0x12340fff) + (cycle * COUNT + i) * 0x1000,
                .selector = (cycle * COUNT + i + 1) * 8,
                .attributes = (names[i] == MSHV_CS ? 0xa09b : 0xc093) | (cycle ? 0x1000 : 0),
            }};
            regs[i] = (struct hv_register_assoc){.name = names[i], .value = expected[i]};
        }
        if (cycle == 0) {
            if (mshv_set_registers(f->vp, 0, regs, COUNT) != TEST_PASS)
                return TEST_FAIL;
        } else if (mshv_expect_ioctl(f->vp, MSHV_SET_VP_REGISTERS, &args,
                                     "SET segment register fields", 0) != TEST_PASS) {
            return TEST_FAIL;
        }
        memset(actual, 0xa5, sizeof(actual));
        if (mshv_get_registers(f->vp, 0, names, actual, COUNT) != TEST_PASS)
            return TEST_FAIL;
        for (unsigned i = 0; i < COUNT; ++i) {
            if (mshv_check_segment_value(names[i], &expected[i].segment, &actual[i].segment) != TEST_PASS)
                return TEST_FAIL;
            memset(&regs[i].value, 0xa5, sizeof(regs[i].value));
        }
        if (mshv_expect_ioctl(f->vp, MSHV_GET_VP_REGISTERS, &args,
                              "GET segment register fields", 0) != TEST_PASS)
            return TEST_FAIL;
        for (unsigned i = 0; i < COUNT; ++i) {
            if (mshv_check_segment_value(names[i], &expected[i].segment, &regs[i].value.segment) != TEST_PASS)
                return TEST_FAIL;
        }
    }
    return TEST_PASS;
}

REGISTER_MSHV_TEST(TL0013, segment_registers,
                   "Segment register field preservation",
                   TLFS_SPEC_V6_0B, "7.9");
