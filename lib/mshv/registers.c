/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Shared general purpose register (GPR) checks.
 * Use RAX, RCX, RDX, RBX with distinct seed-derived values. Poison receive
 * slots before GET, then require exact lower 64-bit values and register names.
 * Separate SET and GET checks allow observation without overwriting state.
 * The upper half of each 128-bit ABI value slot is not asserted for GPRs.
 * Also require unchanged request count, padding and array pointer, plus zero
 * must-be-zero (MBZ) association fields. Both IOCTLs must return zero.
 * These checks exercise register access, not virtual processor execution.
 */
#include <inttypes.h>
#include <string.h>

#include "mshv/mshv.h"

static test_result_t access_gprs(struct mshv_fixture *f, unsigned count,
                                 uint64_t seed, unsigned long request)
{
    const uint32_t names[] = {MSHV_RAX, MSHV_RCX, MSHV_RDX, MSHV_RBX};
    enum { REGISTER_COUNT = sizeof(names) / sizeof(names[0]) };
    struct hv_register_assoc regs[REGISTER_COUNT] = {0};
    struct mshv_vp_registers args = {.count = count, .regs = regs};
    uint64_t expected[REGISTER_COUNT];
    const char *operation = request == MSHV_SET_VP_REGISTERS ? "SET" : "GET";

    if (count == 0 || count > REGISTER_COUNT)
        TFAIL("internal register count: expected 1..%u, actual %u",
              (unsigned)REGISTER_COUNT, count);
    for (unsigned i = 0; i < count; ++i) {
        regs[i].name = names[i];
        expected[i] = seed ^ (MSHV_GPR_REGISTER_STRIDE * i);
        if (request == MSHV_SET_VP_REGISTERS)
            regs[i].value.reg64 = expected[i];
        else
            memset(&regs[i].value, 0xa5, sizeof(regs[i].value));
    }
    if (mshv_expect_ioctl(f->vp, request, &args,
                          request == MSHV_SET_VP_REGISTERS ?
                          "MSHV_SET_VP_REGISTERS GPRs" : "MSHV_GET_VP_REGISTERS GPRs",
                          0) != TEST_PASS)
        return TEST_FAIL;
    if (args.count != count || args.padding != 0 || args.regs != regs)
        TFAIL("%s fd=%d register envelope changed: expected count=%u padding=0 regs=%p, "
              "actual count=%u padding=%u regs=%p",
              operation, f->vp, count, (void *)regs, args.count,
              args.padding, (void *)args.regs);
    for (unsigned i = 0; i < count; ++i) {
        if (regs[i].name != names[i] || regs[i].reserved1 || regs[i].reserved2)
            TFAIL("%s fd=%d association %u: expected name=0x%x and MBZ fields; "
                  "actual name=0x%x reserved1=0x%x reserved2=0x%" PRIx64,
                  operation, f->vp, i, names[i], regs[i].name,
                  regs[i].reserved1, regs[i].reserved2);
        if (regs[i].value.reg64 != expected[i])
            TFAIL("%s fd=%d register 0x%x: expected 0x%016" PRIx64 ", actual 0x%016" PRIx64,
                  operation, f->vp, names[i], expected[i], regs[i].value.reg64);
    }
    return TEST_PASS;
}

test_result_t mshv_set_gprs(struct mshv_fixture *f, unsigned count, uint64_t seed)
{
    return access_gprs(f, count, seed, MSHV_SET_VP_REGISTERS);
}

test_result_t mshv_check_gprs(struct mshv_fixture *f, unsigned count, uint64_t seed)
{
    return access_gprs(f, count, seed, MSHV_GET_VP_REGISTERS);
}

test_result_t mshv_roundtrip(struct mshv_fixture *f, unsigned count, uint64_t seed)
{
    if (mshv_set_gprs(f, count, seed) != TEST_PASS)
        return TEST_FAIL;
    return mshv_check_gprs(f, count, seed);
}

test_result_t mshv_get_registers(int fd, uint32_t vp_index, const uint32_t *names,
                                 union hv_register_value *values, unsigned count)
{
    enum { MAX_COUNT = MSHV_HV_PAGE_SIZE / sizeof(union hv_register_value) };
    struct {
        struct hv_vp_register_header header;
        uint32_t names[MAX_COUNT];
    } input = {.header.vp_index = vp_index};

    if (!count || count > MAX_COUNT)
        TFAIL("internal hypercall GET count: expected 1..%u, actual %u", MAX_COUNT, count);
    memcpy(input.names, names, count * sizeof(*names));
    struct mshv_root_hvcall args = {
        .code = HVCALL_GET_VP_REGISTERS,
        .reps = count,
        .in_sz = sizeof(input.header) + count * sizeof(*names),
        .out_sz = count * sizeof(*values),
        .in_ptr = (uintptr_t)&input,
        .out_ptr = (uintptr_t)values,
    };
    return mshv_expect_hvcall(fd, &args, "GET VP registers", MSHV_HVCALL_SUCCESS);
}

test_result_t mshv_set_registers(int fd, uint32_t vp_index,
                                 const struct hv_register_assoc *regs, unsigned count)
{
    enum { MAX_COUNT = (MSHV_HV_PAGE_SIZE - sizeof(struct hv_vp_register_header)) /
                       sizeof(struct hv_register_assoc) };
    struct {
        struct hv_vp_register_header header;
        struct hv_register_assoc regs[MAX_COUNT];
    } input = {.header.vp_index = vp_index};

    if (!count || count > MAX_COUNT)
        TFAIL("internal hypercall SET count: expected 1..%u, actual %u", MAX_COUNT, count);
    memcpy(input.regs, regs, count * sizeof(*regs));
    struct mshv_root_hvcall args = {
        .code = HVCALL_SET_VP_REGISTERS,
        .reps = count,
        .in_sz = sizeof(input.header) + count * sizeof(*regs),
        .in_ptr = (uintptr_t)&input,
    };
    return mshv_expect_hvcall(fd, &args, "SET VP registers", MSHV_HVCALL_SUCCESS);
}

test_result_t mshv_query_cpuid(struct mshv_fixture *f, uint32_t function,
                               struct mshv_get_vp_cpuid_values *args)
{
    *args = (struct mshv_get_vp_cpuid_values){
        .function = function,
        .eax = UINT32_C(0xa5a5a5a5),
        .ebx = UINT32_C(0xa5a5a5a5),
        .ecx = UINT32_C(0xa5a5a5a5),
        .edx = UINT32_C(0xa5a5a5a5),
    };
    return mshv_expect_ioctl(f->vp, MSHV_GET_VP_CPUID_VALUES, args, "query child CPUID", 0);
}

test_result_t mshv_set_long_mode(struct mshv_fixture *f, uint64_t cr3)
{
    const struct hv_register_assoc mode[] = {
        {.name = MSHV_CR3, .value.reg64 = cr3},
        {.name = MSHV_CR4, .value.reg64 = UINT64_C(0x20)},
        /* Register writes do not perform mode transition side effects. */
        {.name = MSHV_EFER, .value.reg64 = UINT64_C(0x500)},
        {.name = MSHV_CS, .value.segment = {
            .limit = UINT32_MAX, .selector = 8, .attributes = 0xa09b,
        }},
        {.name = MSHV_CR0, .value.reg64 = UINT64_C(0x80010033)},
    };
    return mshv_set_registers(f->vp, 0, mode, sizeof(mode) / sizeof(mode[0]));
}

test_result_t mshv_reject_register_write(int fd, uint32_t vp_index,
                                         const struct hv_register_assoc *reg)
{
    struct {
        struct hv_vp_register_header header;
        struct hv_register_assoc reg;
    } input = {.header.vp_index = vp_index, .reg = *reg};
    struct mshv_root_hvcall args = {
        .code = HVCALL_SET_VP_REGISTERS,
        .reps = 1,
        .in_sz = sizeof(input),
        .in_ptr = (uintptr_t)&input,
    };
    char operation[128];
    snprintf(operation, sizeof(operation),
             "reject register 0x%x high=0x%" PRIx64 " low=0x%" PRIx64,
             reg->name, reg->value.words[1], reg->value.words[0]);
    if (mshv_expect_hvcall(fd, &args, operation, MSHV_HVCALL_REJECTED) != TEST_PASS) {
        union hv_register_value readback;
        if (mshv_get_registers(fd, vp_index, &reg->name, &readback, 1) == TEST_PASS)
            printf("mshv-register unexpected write readback name=0x%x high=0x%" PRIx64
                   " low=0x%" PRIx64 "\n", reg->name, readback.words[1], readback.words[0]);
        return TEST_FAIL;
    }
    return TEST_PASS;
}

test_result_t mshv_check_segment_value(uint32_t name,
                                       const struct hv_x64_segment_register *expected,
                                       const struct hv_x64_segment_register *actual)
{
    uint16_t expected_attributes = expected->attributes & MSHV_SEGMENT_ATTRIBUTES_MASK;
    uint16_t actual_attributes = actual->attributes & MSHV_SEGMENT_ATTRIBUTES_MASK;
    if (actual->base != expected->base || actual->limit != expected->limit ||
        actual->selector != expected->selector || actual_attributes != expected_attributes)
        TFAIL("segment 0x%x: expected base=0x%" PRIx64 " limit=0x%x selector=0x%x attributes=0x%x, "
              "actual base=0x%" PRIx64 " limit=0x%x selector=0x%x attributes=0x%x",
              name, expected->base, expected->limit, (unsigned)expected->selector,
              (unsigned)expected_attributes, actual->base, actual->limit,
              (unsigned)actual->selector, (unsigned)actual_attributes);
    return TEST_PASS;
}
