/* SPDX-License-Identifier: Apache-2.0 */
/*
 * TL0020: Legacy CS limit validation before child VP execution.
 *
 * TLFS 6.0b section 7.9 requires all low 12 limit bits to be ones with G=1.
 * Run a valid protected mode control before setting a malformed CS limit.
 * Requires executable child memory, legacy protected mode and I/O intercepts.
 * Report entry rejection, unrecoverable exceptions or guest completion.
 * Completion tests VP entry only, not accesses at the segment boundary.
 */
#include <errno.h>
#include <inttypes.h>
#include <string.h>
#include <sys/mman.h>

#include "mshv/mshv.h"

#define CODE_GPA UINT32_C(0x20000)
#define MARKER_OFFSET 0x100
#define COMPLETION_MARKER UINT32_C(0x564c494d)
#define EXIT_PORT UINT16_C(0x80)
#define EXIT_VALUE UINT8_C(0x5a)
#define EXIT_OFFSET 12

static test_result_t run_segment(struct mshv_fixture *f, const char *phase,
                                 const volatile uint32_t *marker, struct hv_message *message)
{
    struct mshv_run_vp args;
    memset(&args, 0xa5, sizeof(args));
    printf("mshv-segment-execution phase=%s entering legacy child VP\n", phase);
    fflush(stdout);
    errno = 0;
    int rc = ioctl(f->vp, MSHV_RUN_VP, &args);
    int error = errno;
    memset(message, 0, sizeof(*message));
    if (rc == 0)
        memcpy(message, args.msg_buf, sizeof(*message));
    printf("mshv-segment-execution phase=%s rc=%d errno=%d message=0x%08x payload=%u "
           "marker=0x%x\n", phase, rc, error, message->header.message_type,
           message->header.payload_size, *marker);
    if (rc != 0)
        TFAIL("legacy child VP phase=%s: rc=%d errno=%d (%s)",
              phase, rc, error, strerror(error));
    if (message->header.payload_size > sizeof(message->payload))
        TFAIL("legacy child VP phase=%s: invalid payload size=%u",
              phase, message->header.payload_size);
    return TEST_PASS;
}

static test_result_t check_completion(const struct hv_message *message, uint32_t marker,
                                      const struct hv_x64_segment_register *cs)
{
    if (message->header.message_type != HVMSG_X64_IO_PORT_INTERCEPT ||
        message->header.payload_size < sizeof(struct hv_x64_io_port_intercept_message))
        TFAIL("legacy child completion: expected I/O intercept, actual message=0x%08x payload=%u",
              message->header.message_type, message->header.payload_size);
    struct hv_x64_io_port_intercept_message io;
    memcpy(&io, message->payload, sizeof(io));
    if (io.header.vp_index != 0 || io.header.rip != EXIT_OFFSET ||
        (io.header.instruction_length_cr8 & 15) != 2 ||
        io.header.intercept_access_type != HV_INTERCEPT_ACCESS_WRITE ||
        io.port_number != EXIT_PORT || (io.access_info & 0x1f) != 1 ||
        (uint8_t)io.rax != EXIT_VALUE || io.header.rflags != 2 ||
        marker != COMPLETION_MARKER)
        TFAIL("legacy child completion: VP=%u RIP=0x%" PRIx64 " port=0x%x access=%u "
              "info=0x%x RAX=0x%" PRIx64 " RFLAGS=0x%" PRIx64 " marker=0x%x",
              io.header.vp_index, io.header.rip, io.port_number,
              io.header.intercept_access_type, io.access_info, io.rax, io.header.rflags, marker);
    struct hv_x64_segment_register actual;
    memcpy(&actual, &io.header.cs, sizeof(actual));
    return mshv_check_segment_value(MSHV_CS, cs, &actual);
}

static test_result_t execute_segment(struct mshv_fixture *f, uint8_t *memory)
{
    /* MOV dword ptr [marker], value, MOV AL, value, OUT 0x80, AL, HLT. */
    static const uint8_t code[] = {
        0xc7, 0x05, 0, 0, 0, 0, 0, 0, 0, 0,
        0xb0, EXIT_VALUE, 0xe6, EXIT_PORT, 0xf4,
    };
    uint32_t address = CODE_GPA + MARKER_OFFSET, value = COMPLETION_MARKER;
    memcpy(memory, code, sizeof(code));
    memcpy(memory + 2, &address, sizeof(address));
    memcpy(memory + 6, &value, sizeof(value));
    volatile uint32_t *marker = (void *)(memory + MARKER_OFFSET);
    struct mshv_install_intercept intercept = {
        .access_type_mask = HV_INTERCEPT_ACCESS_MASK_READ | HV_INTERCEPT_ACCESS_MASK_WRITE,
        .intercept_type = HV_INTERCEPT_TYPE_X64_IO_PORT,
        .intercept_parameter = EXIT_PORT,
    };
    const struct hv_register_assoc initial[] = {
        {.name = MSHV_CR0, .value.reg64 = UINT64_C(0x10033)},
        {.name = MSHV_CR3, .value.reg64 = 0},
        {.name = MSHV_CR4, .value.reg64 = 0},
        {.name = MSHV_EFER, .value.reg64 = 0},
        {.name = MSHV_RFLAGS, .value.reg64 = 2},
        {.name = MSHV_RIP, .value.reg64 = 0},
        {.name = MSHV_RSP, .value.reg64 = CODE_GPA + MSHV_HV_PAGE_SIZE},
        {.name = MSHV_SS, .value.segment = {
            .limit = UINT32_MAX, .selector = 0x10, .attributes = 0xc093,
        }},
        {.name = MSHV_DS, .value.segment = {
            .limit = UINT32_MAX, .selector = 0x10, .attributes = 0xc093,
        }},
        {.name = MSHV_ES, .value.segment = {
            .limit = UINT32_MAX, .selector = 0x10, .attributes = 0xc093,
        }},
        {.name = MSHV_FS, .value.segment = {
            .limit = UINT32_MAX, .selector = 0x10, .attributes = 0xc093,
        }},
        {.name = MSHV_GS, .value.segment = {
            .limit = UINT32_MAX, .selector = 0x10, .attributes = 0xc093,
        }},
        {.name = MSHV_LDTR, .value.segment = {.limit = 0xffff, .attributes = 0x82}},
        {.name = MSHV_TR, .value.segment = {
            .limit = 0xffff, .selector = 0x18, .attributes = 0x8b,
        }},
    };
    struct hv_register_assoc cs = {.name = MSHV_CS, .value.segment = {
        .base = CODE_GPA, .limit = UINT32_C(0x12345fff),
        .selector = 8, .attributes = 0xc09b,
    }};
    if (mshv_expect_ioctl(f->partition, MSHV_INSTALL_INTERCEPT, &intercept,
                          "install legacy completion I/O intercept", 0) != TEST_PASS ||
        mshv_set_registers(f->vp, 0, initial, sizeof(initial) / sizeof(initial[0])) != TEST_PASS ||
        mshv_set_registers(f->vp, 0, &cs, 1) != TEST_PASS)
        return TEST_FAIL;
    struct hv_message message;
    if (run_segment(f, "control", marker, &message) != TEST_PASS ||
        check_completion(&message, *marker, &cs.value.segment) != TEST_PASS)
        return TEST_FAIL;
    const struct hv_register_assoc restart = {.name = MSHV_RIP, .value.reg64 = 0};
    if (mshv_set_registers(f->vp, 0, &restart, 1) != TEST_PASS)
        return TEST_FAIL;
    *marker = 0;
    cs.value.segment.limit &= ~UINT32_C(1);
    struct {
        struct hv_vp_register_header header;
        struct hv_register_assoc reg;
    } input = {.reg = cs};
    struct mshv_root_hvcall args = {
        .code = HVCALL_SET_VP_REGISTERS, .reps = 1,
        .in_sz = sizeof(input), .in_ptr = (uintptr_t)&input,
    };
    errno = 0;
    int rc = ioctl(f->vp, MSHV_ROOT_HVCALL, &args);
    int error = errno;
    printf("mshv-segment-execution SET CS limit=0x%x rc=%d errno=%d status=0x%04x reps=%u/1\n",
           cs.value.segment.limit, rc, error, args.status, args.reps);
    int rejected = rc == -1 && error && args.status == HV_STATUS_INVALID_PARAMETER && args.reps == 0;
    if (!rejected && (rc != 0 || args.status != 0 || args.reps != 1))
        TFAIL("SET invalid CS limit: expected success or INVALID_PARAMETER with zero reps");
    union hv_register_value actual;
    if (mshv_get_registers(f->vp, 0, &cs.name, &actual, 1) != TEST_PASS)
        return TEST_FAIL;
    printf("mshv-segment-execution before run CS limit=0x%x attributes=0x%x\n",
           actual.segment.limit, actual.segment.attributes);
    if (rejected)
        cs.value.segment.limit |= 1;
    if (mshv_check_segment_value(MSHV_CS, &cs.value.segment, &actual.segment) != TEST_PASS)
        return TEST_FAIL;
    if (rejected) {
        printf("mshv-segment-execution malformed limit rejected before VP entry\n");
        return TEST_PASS;
    }
    if (run_segment(f, "invalid-cs-limit", marker, &message) != TEST_PASS)
        return TEST_FAIL;
    if (message.header.message_type == HVMSG_INVALID_VP_REGISTER_VALUE) {
        if (message.header.payload_size < sizeof(struct hv_invalid_vp_register_message))
            TFAIL("invalid CS limit: short InvalidVpRegisterValue payload=%u",
                  message.header.payload_size);
        struct hv_invalid_vp_register_message invalid;
        memcpy(&invalid, message.payload, sizeof(invalid));
        if (invalid.vp_index != 0 || *marker != 0)
            TFAIL("invalid CS limit: unexpected VP=%u marker=0x%x", invalid.vp_index, *marker);
        TFAIL("accepted malformed CS limit blocked VP entry with InvalidVpRegisterValue");
    }
    if (message.header.message_type == HVMSG_UNRECOVERABLE_EXCEPTION)
        TFAIL("accepted malformed CS limit caused an unrecoverable child exception marker=0x%x",
              *marker);
    if (check_completion(&message, *marker, &cs.value.segment) != TEST_PASS)
        return TEST_FAIL;
    TFAIL("accepted malformed CS limit executed legacy child code without an entry failure");
}

static test_result_t segment_limit_execution(struct mshv_fixture *f)
{
    if (mshv_create_configured(f, MSHV_PARTITION_FLAGS_NONE, MSHV_TLFS_BASIC_FEATURES) != TEST_PASS)
        return TEST_FAIL;
    uint8_t *memory = mmap(NULL, MSHV_HV_PAGE_SIZE, PROT_READ | PROT_WRITE,
                            MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED)
        TFAIL("allocate legacy guest memory: errno=%d (%s)", errno, strerror(errno));
    struct mshv_user_mem_region region = {
        .size = MSHV_HV_PAGE_SIZE, .guest_pfn = CODE_GPA / MSHV_HV_PAGE_SIZE,
        .userspace_addr = (uintptr_t)memory,
        .flags = (1U << MSHV_SET_MEM_BIT_WRITABLE) | (1U << MSHV_SET_MEM_BIT_EXECUTABLE),
    };
    test_result_t result = mshv_expect_ioctl(f->partition, MSHV_SET_GUEST_MEMORY, &region,
                                             "map legacy guest memory", 0);
    if (result == TEST_PASS) {
        result = execute_segment(f, memory);
        region.flags = 1U << MSHV_SET_MEM_BIT_UNMAP;
        if (mshv_expect_ioctl(f->partition, MSHV_SET_GUEST_MEMORY, &region,
                              "unmap legacy guest memory", 0) != TEST_PASS)
            result = TEST_FAIL;
    }
    if (munmap(memory, MSHV_HV_PAGE_SIZE) != 0)
        TFAIL("release legacy guest memory: errno=%d (%s)", errno, strerror(errno));
    return result;
}

REGISTER_MSHV_TEST(TL0020, segment_limit_execution,
                   "Legacy CS limit validation before child VP execution",
                   TLFS_SPEC_V6_0B, "7.9");
