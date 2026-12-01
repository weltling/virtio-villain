/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0014: Descriptor table register field preservation.
 *
 * TLFS 6.0b section 7.9 defines the 16 bit limit and 64 bit base for table
 * registers. Sections 7.10.1 and 7.10.2 support IDTR and GDTR access.
 * Requires x86-64 table and long mode register access. No VP execution.
 * Ignore padding in returned table values.
 */
#include <inttypes.h>
#include <string.h>

#include "mshv/mshv.h"

static test_result_t check_table(uint32_t name, const struct hv_x64_table_register *expected,
                                 const struct hv_x64_table_register *actual)
{
    if (actual->base != expected->base || actual->limit != expected->limit)
        TFAIL("table 0x%x: expected base=0x%" PRIx64 " limit=0x%x, actual base=0x%" PRIx64 " limit=0x%x",
              name, expected->base, (unsigned)expected->limit, actual->base, (unsigned)actual->limit);
    return TEST_PASS;
}

static test_result_t table_registers(struct mshv_fixture *f)
{
    const uint32_t names[] = {MSHV_IDTR, MSHV_GDTR};
    struct hv_register_assoc regs[2] = {0};
    union hv_register_value expected[2], actual[2];
    struct mshv_vp_registers args = {.count = 2, .regs = regs};
    const uint16_t limits[2][2] = {{0x0123, 0xfedc}, {UINT16_MAX, 0}};

    if (mshv_create_configured(f, MSHV_PARTITION_FLAGS_NONE, MSHV_TLFS_BASIC_FEATURES) != TEST_PASS ||
        mshv_set_long_mode(f, 0) != TEST_PASS)
        return TEST_FAIL;
    for (unsigned cycle = 0; cycle < 2; ++cycle) {
        for (unsigned i = 0; i < 2; ++i) {
            expected[i] = (union hv_register_value){.table = {
                .base = (cycle ? UINT64_C(0xffff800076540000) : UINT64_C(0x1234500000)) + i * 0x1000,
                .limit = limits[cycle][i],
            }};
            regs[i] = (struct hv_register_assoc){.name = names[i], .value = expected[i]};
        }
        if (cycle == 0) {
            if (mshv_set_registers(f->vp, 0, regs, 2) != TEST_PASS)
                return TEST_FAIL;
        } else if (mshv_expect_ioctl(f->vp, MSHV_SET_VP_REGISTERS, &args,
                                     "SET descriptor table fields", 0) != TEST_PASS) {
            return TEST_FAIL;
        }
        memset(actual, 0xa5, sizeof(actual));
        if (mshv_get_registers(f->vp, 0, names, actual, 2) != TEST_PASS)
            return TEST_FAIL;
        for (unsigned i = 0; i < 2; ++i) {
            if (check_table(names[i], &expected[i].table, &actual[i].table) != TEST_PASS)
                return TEST_FAIL;
            memset(&regs[i].value, 0xa5, sizeof(regs[i].value));
        }
        if (mshv_expect_ioctl(f->vp, MSHV_GET_VP_REGISTERS, &args,
                              "GET descriptor table fields", 0) != TEST_PASS)
            return TEST_FAIL;
        for (unsigned i = 0; i < 2; ++i) {
            if (check_table(names[i], &expected[i].table, &regs[i].value.table) != TEST_PASS)
                return TEST_FAIL;
        }
    }
    return TEST_PASS;
}

REGISTER_MSHV_TEST(TL0014, table_registers,
                   "Descriptor table register field preservation",
                   TLFS_SPEC_V6_0B, "7.9");
