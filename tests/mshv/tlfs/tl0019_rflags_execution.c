/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0019: RFLAGS validation before child VP execution.
 *
 * TLFS 6.0b section 7.10.1 requires architectural fixed bits to be valid.
 * If RFLAGS=0 is accepted, run the VP and report the resulting failure.
 * Section 7.3 describes the invalid register exit on resume.
 * Requires executable child memory, long mode and I/O intercepts.
 * Execute a valid control before the invalid run. Do not repair or retry.
 * Expected failure while invalid RFLAGS are rejected only on VP entry.
 */
#include <errno.h>
#include <inttypes.h>
#include <string.h>

#include "mshv/mshv.h"

#define CODE_GVA MSHV_GVA_VIRTUAL_BASE
#define RESULT_GVA (CODE_GVA + MSHV_HV_PAGE_SIZE)
#define STACK_GVA (RESULT_GVA + MSHV_HV_PAGE_SIZE)
#define COMPLETION_MARKER UINT64_C(0x564f52554e464c47)
#define EXIT_PORT UINT16_C(0x80)
#define EXIT_VALUE UINT8_C(0x5a)
#define EXIT_OFFSET 34

struct execution_result {
    uint64_t rflags;
    uint64_t marker;
};

static void install_guest_code(struct mshv_paging_fixture *tables)
{
    /* PUSHFQ, POP RAX, store flags, store a marker, OUT 0x80, AL. */
    static const uint8_t code[] = {
        0x9c, 0x58,
        0x48, 0xa3, 0, 0, 0, 0, 0, 0, 0, 0,
        0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0,
        0x48, 0xa3, 0, 0, 0, 0, 0, 0, 0, 0,
        0xb0, EXIT_VALUE, 0xe6, EXIT_PORT, 0xf4,
    };
    uint8_t *guest = (uint8_t *)tables->memory + 4 * MSHV_HV_PAGE_SIZE;
    uint64_t flags_gva = RESULT_GVA;
    uint64_t marker_gva = RESULT_GVA + offsetof(struct execution_result, marker);
    uint64_t marker = COMPLETION_MARKER;
    memcpy(guest, code, sizeof(code));
    memcpy(guest + 4, &flags_gva, sizeof(flags_gva));
    memcpy(guest + 14, &marker, sizeof(marker));
    memcpy(guest + 24, &marker_gva, sizeof(marker_gva));
    tables->walk[3][1] |= MSHV_PTE_WRITABLE;
}

static test_result_t prepare_execution(struct mshv_fixture *f, volatile struct execution_result *result)
{
    result->rflags = result->marker = 0;
    const struct hv_register_assoc regs[] = {
        {.name = MSHV_RIP, .value.reg64 = CODE_GVA},
        {.name = MSHV_RSP, .value.reg64 = STACK_GVA},
    };
    return mshv_set_registers(f->vp, 0, regs, sizeof(regs) / sizeof(regs[0]));
}

static test_result_t run_guest(struct mshv_fixture *f, const char *phase,
                               const volatile struct execution_result *result,
                               struct hv_message *message)
{
    struct mshv_run_vp args;
    memset(&args, 0xa5, sizeof(args));
    printf("mshv-vp-run phase=%s entering child VP\n", phase);
    fflush(stdout);
    errno = 0;
    int rc = ioctl(f->vp, MSHV_RUN_VP, &args);
    int error = errno;
    memset(message, 0, sizeof(*message));
    if (rc == 0)
        memcpy(message, args.msg_buf, sizeof(*message));
    printf("mshv-vp-run phase=%s rc=%d errno=%d message=0x%08x payload=%u "
           "guest_rflags=0x%" PRIx64 " marker=0x%" PRIx64 "\n",
           phase, rc, error, message->header.message_type, message->header.payload_size,
           result->rflags, result->marker);
    if (rc != 0)
        TFAIL("run child VP phase=%s: expected intercept, actual rc=%d errno=%d (%s)",
              phase, rc, error, strerror(error));
    if (message->header.payload_size > sizeof(message->payload))
        TFAIL("child VP phase=%s: invalid intercept payload size=%u",
              phase, message->header.payload_size);
    return TEST_PASS;
}

static test_result_t check_completed(const struct hv_message *message,
                                     const volatile struct execution_result *result)
{
    if (message->header.message_type != HVMSG_X64_IO_PORT_INTERCEPT ||
        message->header.payload_size < sizeof(struct hv_x64_io_port_intercept_message))
        TFAIL("child completion: expected I/O intercept, actual message=0x%08x payload=%u",
              message->header.message_type, message->header.payload_size);
    struct hv_x64_io_port_intercept_message io;
    memcpy(&io, message->payload, sizeof(io));
    if (io.header.vp_index != 0 || io.header.rip != CODE_GVA + EXIT_OFFSET ||
        (io.header.instruction_length_cr8 & 15) != 2 ||
        io.header.intercept_access_type != HV_INTERCEPT_ACCESS_WRITE ||
        io.port_number != EXIT_PORT || (io.access_info & 0x1f) != 1 ||
        (uint8_t)io.rax != EXIT_VALUE)
        TFAIL("child completion: unexpected VP=%u RIP=0x%" PRIx64 " port=0x%x "
              "access=%u info=0x%x RAX=0x%" PRIx64,
              io.header.vp_index, io.header.rip, io.port_number,
              io.header.intercept_access_type, io.access_info, io.rax);
    if (result->marker != COMPLETION_MARKER || result->rflags != 2 || io.header.rflags != 2)
        TFAIL("child completion: expected marker=0x%" PRIx64 " and RFLAGS=0x2, "
              "actual marker=0x%" PRIx64 " guest RFLAGS=0x%" PRIx64 " intercept RFLAGS=0x%" PRIx64,
              COMPLETION_MARKER, result->marker, result->rflags, io.header.rflags);
    return TEST_PASS;
}

static test_result_t execute_rflags(struct mshv_fixture *f, struct mshv_paging_fixture *tables)
{
    struct mshv_install_intercept intercept = {
        .access_type_mask = HV_INTERCEPT_ACCESS_MASK_READ | HV_INTERCEPT_ACCESS_MASK_WRITE,
        .intercept_type = HV_INTERCEPT_TYPE_X64_IO_PORT,
        .intercept_parameter = EXIT_PORT,
    };
    if (mshv_expect_ioctl(f->partition, MSHV_INSTALL_INTERCEPT, &intercept,
                          "install child completion I/O intercept", 0) != TEST_PASS)
        return TEST_FAIL;
    const struct hv_register_assoc initial_state[] = {
        {.name = MSHV_RFLAGS, .value.reg64 = 2},
        {.name = MSHV_SS, .value.segment = {
            .limit = UINT32_MAX, .selector = 0x10, .attributes = 0xc093,
        }},
        {.name = MSHV_DS, .value.segment = {
            .limit = UINT32_MAX, .selector = 0x10, .attributes = 0xc093,
        }},
        {.name = MSHV_ES, .value.segment = {
            .limit = UINT32_MAX, .selector = 0x10, .attributes = 0xc093,
        }},
        {.name = MSHV_LDTR, .value.segment = {.limit = 0xffff, .attributes = 0x82}},
        {.name = MSHV_TR, .value.segment = {
            .limit = 0xffff, .selector = 0x18, .attributes = 0x8b,
        }},
    };
    if (mshv_set_registers(f->vp, 0, initial_state,
                            sizeof(initial_state) / sizeof(initial_state[0])) != TEST_PASS)
        return TEST_FAIL;
    install_guest_code(tables);
    volatile struct execution_result *result =
        (void *)((uint8_t *)tables->memory + 5 * MSHV_HV_PAGE_SIZE);
    struct hv_message message;
    if (prepare_execution(f, result) != TEST_PASS ||
        run_guest(f, "control", result, &message) != TEST_PASS ||
        check_completed(&message, result) != TEST_PASS ||
        prepare_execution(f, result) != TEST_PASS)
        return TEST_FAIL;
    struct {
        struct hv_vp_register_header header;
        struct hv_register_assoc reg;
    } input = {.reg = {.name = MSHV_RFLAGS, .value.reg64 = 0}};
    struct mshv_root_hvcall args = {
        .code = HVCALL_SET_VP_REGISTERS,
        .reps = 1,
        .in_sz = sizeof(input),
        .in_ptr = (uintptr_t)&input,
    };
    errno = 0;
    int rc = ioctl(f->vp, MSHV_ROOT_HVCALL, &args);
    int error = errno;
    printf("mshv-rflags-execution SET RFLAGS=0 rc=%d errno=%d status=0x%04x reps=%u/1\n",
           rc, error, args.status, args.reps);
    int rejected = rc == -1 && error && args.status == HV_STATUS_INVALID_PARAMETER && args.reps == 0;
    if (!rejected && (rc != 0 || args.status != 0 || args.reps != 1))
        TFAIL("SET invalid RFLAGS: expected success or INVALID_PARAMETER with zero reps");
    const uint32_t name = MSHV_RFLAGS;
    union hv_register_value value;
    if (mshv_get_registers(f->vp, 0, &name, &value, 1) != TEST_PASS)
        return TEST_FAIL;
    printf("mshv-rflags-execution before run RFLAGS=0x%" PRIx64 "\n", value.reg64);
    if (value.reg64 != (rejected ? 2 : 0) || value.words[1] != 0)
        TFAIL("invalid RFLAGS write: unexpected readback high=0x%" PRIx64 " low=0x%" PRIx64,
              value.words[1], value.reg64);
    if (rejected) {
        printf("mshv-rflags-execution invalid value rejected before VP entry\n");
        return TEST_PASS;
    }
    if (run_guest(f, "invalid-rflags", result, &message) != TEST_PASS)
        return TEST_FAIL;
    if (message.header.message_type == HVMSG_INVALID_VP_REGISTER_VALUE) {
        if (message.header.payload_size < sizeof(struct hv_invalid_vp_register_message))
            TFAIL("invalid RFLAGS resume: short InvalidVpRegisterValue payload=%u",
                  message.header.payload_size);
        struct hv_invalid_vp_register_message invalid;
        memcpy(&invalid, message.payload, sizeof(invalid));
        if (invalid.vp_index != 0 || result->marker != 0 || result->rflags != 0)
            TFAIL("invalid RFLAGS resume executed guest code or reported wrong VP: "
                  "VP=%u marker=0x%" PRIx64 " guest RFLAGS=0x%" PRIx64,
                  invalid.vp_index, result->marker, result->rflags);
        TFAIL("accepted RFLAGS=0 stopped child VP with InvalidVpRegisterValue");
    }
    if (message.header.message_type == HVMSG_X64_IO_PORT_INTERCEPT)
        TFAIL("accepted RFLAGS=0 executed child code: guest RFLAGS=0x%" PRIx64 " marker=0x%" PRIx64,
              result->rflags, result->marker);
    TFAIL("accepted RFLAGS=0 produced child exit message=0x%08x payload=%u",
          message.header.message_type, message.header.payload_size);
}

static test_result_t rflags_execution(struct mshv_fixture *f)
{
    struct mshv_paging_fixture tables;
    uint8_t flags = (1U << MSHV_SET_MEM_BIT_WRITABLE) | (1U << MSHV_SET_MEM_BIT_EXECUTABLE);
    if (mshv_create_paging_fixture(f, &tables, flags) != TEST_PASS)
        return TEST_FAIL;
    test_result_t result = execute_rflags(f, &tables);
    if (mshv_release_page_tables(f, &tables) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_MSHV_TEST_XFAIL(TL0019, rflags_execution,
                   "RFLAGS validation before child VP execution",
                   TLFS_SPEC_V6_0B, "7.10.1");
