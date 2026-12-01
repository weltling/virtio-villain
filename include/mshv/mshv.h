/* SPDX-License-Identifier: Apache-2.0 */
#ifndef MSHV_TEST_H
#define MSHV_TEST_H

#include <stdint.h>
#include <stddef.h>
#include <linux/types.h>
#include <sys/ioctl.h>
/* Diagnostic and command line tag shared with the host, mshv.TAG. */
#define RIG_TAG "mshv"
#include "rig/appliance.h"

#if !defined(__x86_64__)
#error "The MSHV test ABI supports x86_64 only"
#endif

enum mshv_cpuid_leaf {
    MSHV_X86_CPUID_FEATURES = 0x00000001,
    HYPERV_CPUID_VENDOR_AND_MAX_FUNCTIONS = 0x40000000,
    HYPERV_CPUID_INTERFACE = 0x40000001,
    HYPERV_CPUID_SYSTEM_IDENTITY = 0x40000002,
    HYPERV_CPUID_FEATURES = 0x40000003,
    HYPERV_CPUID_IMPLEMENTATION_LIMITS = 0x40000005,
};

#define MSHV_X86_CPUID_EXTENDED_MAX UINT32_C(0x80000000)
#define MSHV_X86_CPUID_EXTENDED_FEATURES UINT32_C(0x80000001)
#define MSHV_X86_CPUID_NX (UINT32_C(1) << 20)

/* CPUID(1).ECX, named as in the selected kernel's hvgdk_mini.h. */
#define HYPERV_HYPERVISOR_PRESENT_BIT UINT32_C(0x80000000)

/* HYPERV_CPUID_INTERFACE.EAX encodes little endian ASCII "Hv#1". */
#define MSHV_HYPERV_INTERFACE_HV1_SIGNATURE UINT32_C(0x31237648)

/* HYPERV_CPUID_FEATURES.EBX privilege bits from hvgdk_mini.h. */
enum mshv_hyperv_partition_privilege {
    HV_CREATE_PARTITIONS = 1U << 0,
    HV_ISOLATION = 1U << 22,
};

#define MSHV_PARTITION_FLAGS_NONE UINT64_C(0)

/* Arbitrary GPR test patterns, not Hyper-V ABI constants. */
#define MSHV_GPR_SEED_ASCENDING UINT64_C(0x0123456789abcdef)
#define MSHV_GPR_SEED_DESCENDING UINT64_C(0xfedcba9876543210)
#define MSHV_GPR_SEED_LIFECYCLE UINT64_C(0x123456789abcdef0)
#define MSHV_GPR_SEED_VP_FIRST UINT64_C(0x1020304050607080)
#define MSHV_GPR_PATTERN_EDGE_BITS UINT64_C(0x8000000000000001)
#define MSHV_GPR_REGISTER_STRIDE UINT64_C(0x1111111111111111)
#define MSHV_GPR_CYCLE_XOR UINT64_C(0x0101010101010101)
#define MSHV_GPR_LOW32_MASK UINT64_C(0x00000000ffffffff)

#define MSHV_GPR_SEED_MISMATCHED_ROUTING UINT64_C(0x1122334455667788)
#define MSHV_GPR_SEED_INVALID_DESCRIPTOR UINT64_C(0x2233445566778899)
#define MSHV_GPR_SEED_NULL_POINTER_FAULTS UINT64_C(0x33445566778899aa)
#define MSHV_GPR_SEED_CREATION_BOUNDARIES UINT64_C(0x445566778899aabb)
#define MSHV_GPR_SEED_UNINITIALIZED_PARTITION UINT64_C(0x5566778899aabbcc)
#define MSHV_GPR_SEED_VP_CPUID UINT64_C(0x66778899aabbccdd)
#define MSHV_GPR_SEED_VP_STATE UINT64_C(0x778899aabbccddee)
#define MSHV_GPR_SEED_PARTITION_PROPERTY UINT64_C(0x8899aabbccddeeff)
#define MSHV_GPR_SEED_GUEST_MEMORY UINT64_C(0x99aabbccddeeff00)
#define MSHV_GPR_SEED_IRQ_EVENTFD UINT64_C(0xaabbccddeeff0011)

#define MSHV_GPR_SEED_INVALID_COUNT UINT64_C(0x1111222233334444)
#define MSHV_GPR_SEED_NULL_ARGUMENT UINT64_C(0x5555666677778888)
#define MSHV_GPR_SEED_NULL_REGISTERS UINT64_C(0x9999aaaabbbbcccc)
#define MSHV_GPR_SEED_FORBIDDEN_REGISTER UINT64_C(0xdeadbeef12345678)

struct hv_x64_segment_register {
    uint64_t base;
    uint32_t limit;
    uint16_t selector;
    uint16_t attributes;
};

struct hv_x64_table_register {
    uint16_t padding[3];
    uint16_t limit;
    uint64_t base;
};

#define MSHV_SEGMENT_ATTRIBUTES_MASK UINT16_C(0xf0ff)
#define MSHV_SEGMENT_RESERVED_ATTRIBUTES UINT16_C(0x0f00)
#define MSHV_SEGMENT_LONG UINT16_C(0x2000)
#define MSHV_SEGMENT_GRANULARITY UINT16_C(0x8000)

union hv_register_value {
    uint64_t words[2];
    uint64_t reg64;
    struct hv_x64_segment_register segment;
    struct hv_x64_table_register table;
} __attribute__((aligned(16)));

/* TLFS register association: MBZ fields and a 128-bit value slot. */
struct hv_register_assoc {
    uint32_t name;
    uint32_t reserved1;
    uint64_t reserved2;
    union hv_register_value value;
} __attribute__((packed, aligned(16)));

struct hv_vp_register_header {
    uint64_t partition_id;
    uint32_t vp_index;
    uint8_t input_vtl;
    uint8_t reserved[3];
};

struct hv_input_set_partition_property {
    uint64_t partition_id;
    uint64_t property_code;
    uint64_t property_value;
};

struct hv_input_translate_gva {
    uint64_t partition_id;
    uint32_t vp_index;
    uint32_t reserved;
    uint64_t flags;
    uint64_t gva_page;
};

struct hv_output_translate_gva {
    uint64_t result;
    uint64_t gpa_page;
};

struct hv_message_header {
    uint32_t message_type;
    uint8_t payload_size;
    uint8_t message_flags;
    uint8_t reserved[2];
    uint64_t sender;
} __attribute__((packed));

struct hv_message {
    struct hv_message_header header;
    uint8_t payload[240];
} __attribute__((packed));

struct hv_x64_intercept_message_header {
    uint32_t vp_index;
    uint8_t instruction_length_cr8;
    uint8_t intercept_access_type;
    uint16_t execution_state;
    struct hv_x64_segment_register cs;
    uint64_t rip;
    uint64_t rflags;
} __attribute__((packed));

struct hv_x64_io_port_intercept_message {
    struct hv_x64_intercept_message_header header;
    uint16_t port_number;
    uint8_t access_info;
    uint8_t instruction_byte_count;
    uint32_t reserved;
    uint64_t rax;
    uint8_t instruction_bytes[16];
    struct hv_x64_segment_register ds;
    struct hv_x64_segment_register es;
    uint64_t rcx;
    uint64_t rsi;
    uint64_t rdi;
} __attribute__((packed));

struct hv_invalid_vp_register_message {
    uint32_t vp_index;
    uint32_t reserved;
};

#define HVMSG_INVALID_VP_REGISTER_VALUE UINT32_C(0x80000020)
#define HVMSG_UNRECOVERABLE_EXCEPTION UINT32_C(0x80000021)
#define HVMSG_X64_IO_PORT_INTERCEPT UINT32_C(0x80010000)
#define HV_INTERCEPT_TYPE_X64_IO_PORT UINT32_C(0)
#define HV_INTERCEPT_ACCESS_WRITE UINT8_C(1)
#define HV_INTERCEPT_ACCESS_MASK_READ UINT32_C(1)
#define HV_INTERCEPT_ACCESS_MASK_WRITE UINT32_C(2)

enum hv_translate_gva_result_code {
    HV_TRANSLATE_GVA_SUCCESS = 0,
    HV_TRANSLATE_GVA_PAGE_NOT_PRESENT = 1,
    HV_TRANSLATE_GVA_PRIVILEGE_VIOLATION = 2,
    HV_TRANSLATE_GVA_INVALID_PAGE_TABLE_FLAGS = 3,
    HV_TRANSLATE_GVA_GPA_UNMAPPED = 4,
};

#include "mshv/ioctls.h"

_Static_assert(sizeof(union hv_register_value) == 16, "register value size ABI");
_Static_assert(_Alignof(union hv_register_value) == 16, "register value alignment ABI");
_Static_assert(sizeof(struct hv_x64_segment_register) == 16, "segment register ABI");
_Static_assert(sizeof(struct hv_x64_table_register) == 16, "table register ABI");
_Static_assert(offsetof(struct hv_x64_table_register, limit) == 6, "table limit ABI");
_Static_assert(offsetof(struct hv_x64_table_register, base) == 8, "table base ABI");
_Static_assert(sizeof(struct hv_register_assoc) == 32, "register association ABI");
_Static_assert(offsetof(struct hv_register_assoc, value) == 16, "register value ABI");
_Static_assert(sizeof(struct mshv_vp_registers) == 16, "register ioctl ABI");
_Static_assert(sizeof(struct mshv_create_partition) == 16, "partition ioctl ABI");
_Static_assert(sizeof(struct mshv_create_vp) == 4, "VP ioctl ABI");
_Static_assert(sizeof(struct mshv_run_vp) == 256, "run VP ioctl ABI");
_Static_assert(MSHV_RUN_VP == _IOR(MSHV_IOCTL, 0x00, struct mshv_run_vp), "run VP request ABI");
_Static_assert(sizeof(struct mshv_install_intercept) == 16, "install intercept ioctl ABI");
_Static_assert(MSHV_INSTALL_INTERCEPT == _IOW(MSHV_IOCTL, 0xf0, struct mshv_install_intercept),
               "install intercept request ABI");
_Static_assert(sizeof(struct hv_message_header) == 16, "message header ABI");
_Static_assert(sizeof(struct hv_message) == 256, "message ABI");
_Static_assert(sizeof(struct hv_x64_intercept_message_header) == 40, "intercept header ABI");
_Static_assert(sizeof(struct hv_x64_io_port_intercept_message) == 128, "I/O intercept ABI");
_Static_assert(sizeof(struct hv_invalid_vp_register_message) == 8, "invalid register intercept ABI");
_Static_assert(sizeof(struct mshv_root_hvcall) == 32, "hypercall ioctl ABI");
_Static_assert(offsetof(struct mshv_root_hvcall, in_ptr) == 16, "hypercall input pointer ABI");
_Static_assert(MSHV_ROOT_HVCALL == 0xc020b807UL, "hypercall request ABI");
_Static_assert(sizeof(struct mshv_translate_gva) == 32, "translation ioctl ABI");
_Static_assert(MSHV_TRANSLATE_GVA == 0xc020b8f2UL, "translation request ABI");
_Static_assert(sizeof(struct hv_vp_register_header) == 16, "register hypercall header ABI");
_Static_assert(sizeof(struct hv_input_set_partition_property) == 24, "property hypercall ABI");
_Static_assert(sizeof(struct hv_input_translate_gva) == 32, "translation hypercall input ABI");
_Static_assert(sizeof(struct hv_output_translate_gva) == 16, "translation hypercall output ABI");
_Static_assert(sizeof(enum hv_translate_gva_result_code) == 4, "translation result ABI");

enum mshv_hyperv_register_name {
    MSHV_RAX = 0x00020000,
    MSHV_RCX = 0x00020001,
    MSHV_RDX = 0x00020002,
    MSHV_RBX = 0x00020003,
    MSHV_RSP = 0x00020004,
    MSHV_RIP = 0x00020010,
    MSHV_RFLAGS = 0x00020011,
    MSHV_XMM0 = 0x00030000,
    MSHV_XMM1 = 0x00030001,
    MSHV_CR0 = 0x00040000,
    MSHV_CR3 = 0x00040002,
    MSHV_CR4 = 0x00040003,
    MSHV_ES = 0x00060000,
    MSHV_CS = 0x00060001,
    MSHV_SS = 0x00060002,
    MSHV_DS = 0x00060003,
    MSHV_FS = 0x00060004,
    MSHV_GS = 0x00060005,
    MSHV_LDTR = 0x00060006,
    MSHV_TR = 0x00060007,
    MSHV_IDTR = 0x00070000,
    MSHV_GDTR = 0x00070001,
    MSHV_EFER = 0x00080001,
    MSHV_GUEST_OS_ID = 0x00090002,
    MSHV_VP_INDEX = 0x00090003,
    MSHV_EXPLICIT_SUSPEND = 0,
    MSHV_INTERCEPT_SUSPEND = 1,
};

enum mshv_hyperv_hypercall_code {
    HVCALL_SET_PARTITION_PROPERTY = 0x0045,
    HVCALL_GET_VP_REGISTERS = 0x0050,
    HVCALL_SET_VP_REGISTERS = 0x0051,
    HVCALL_TRANSLATE_VIRTUAL_ADDRESS = 0x0052,
};

#define HV_STATUS_INVALID_PARAMETER UINT16_C(0x0005)

enum mshv_hyperv_partition_property {
    HV_PARTITION_PROPERTY_PRIVILEGE_FLAGS = 0x00010000,
    HV_PARTITION_PROPERTY_SYNTHETIC_PROC_FEATURES = 0x00010001,
};

#define MSHV_HV_FEATURE_HYPERVISOR_PRESENT (UINT64_C(1) << 0)
#define MSHV_HV_FEATURE_HV1 (UINT64_C(1) << 1)
#define MSHV_HV_FEATURE_SYNIC (UINT64_C(1) << 4)
#define MSHV_HV_FEATURE_HYPERCALL_REGS (UINT64_C(1) << 7)
#define MSHV_HV_FEATURE_VP_INDEX (UINT64_C(1) << 8)
#define MSHV_TLFS_BASIC_FEATURES \
    (MSHV_HV_FEATURE_HYPERVISOR_PRESENT | MSHV_HV_FEATURE_HV1 | MSHV_HV_FEATURE_VP_INDEX)
#define MSHV_HV_CPUID_ACCESS_VP_INDEX (UINT32_C(1) << 6)

#define HV_TRANSLATE_GVA_VALIDATE_READ UINT64_C(0x0001)
#define HV_TRANSLATE_GVA_VALIDATE_WRITE UINT64_C(0x0002)
#define HV_TRANSLATE_GVA_VALIDATE_EXECUTE UINT64_C(0x0004)
#define HV_TRANSLATE_GVA_SET_PAGE_TABLE_BITS UINT64_C(0x0010)
/* MSHV extends the TLFS 6.0b flags with explicit supervisor access context. */
#define HV_TRANSLATE_GVA_SUPERVISOR_ACCESS UINT64_C(0x0040)

#define MSHV_GVA_GUEST_BASE UINT64_C(0x10000)
#define MSHV_GVA_VIRTUAL_BASE UINT64_C(0x200000)
#define MSHV_GVA_PAGE_MASK UINT64_C(0xfff)
#define MSHV_PTE_PRESENT UINT64_C(0x01)
#define MSHV_PTE_WRITABLE UINT64_C(0x02)
#define MSHV_PTE_ACCESSED UINT64_C(0x20)
#define MSHV_PTE_DIRTY UINT64_C(0x40)
#define MSHV_PTE_NX (UINT64_C(1) << 63)
#define MSHV_X64_EFER_NXE UINT64_C(0x800)

enum {
    MSHV_GVA_LEVELS = 4,
    MSHV_GVA_PAGES = 6,
};

enum mshv_translation_path {
    MSHV_TRANSLATE_HVCALL,
    MSHV_TRANSLATE_IOCTL,
    MSHV_TRANSLATE_PATH_COUNT,
};

enum mshv_hvcall_expectation {
    MSHV_HVCALL_SUCCESS,
    MSHV_HVCALL_REJECTED,
};

struct mshv_fixture {
    int device;
    int partition;
    int vp;
};

struct mshv_paging_fixture {
    uint64_t *memory;
    uint64_t *walk[MSHV_GVA_LEVELS];
    struct mshv_user_mem_region region;
    int mapped;
};

#define TLFS_SPEC_V6_0B "6.0b"

#define REGISTER_MSHV_TEST(name, func, description, specver, sect) \
    RIG_REGISTER_TEST_SPEC(mshv_registry, name, func, description, specver, sect)

#define REGISTER_MSHV_TEST_XFAIL(name, func, description, specver, sect) \
    RIG_REGISTER_TEST_SPEC_XFAIL(mshv_registry, name, func, description, specver, sect)

extern const struct rig_test_entry __start_mshv_registry[];
extern const struct rig_test_entry __stop_mshv_registry[];

int mshv_preflight(void);
void mshv_init_context(void *context);
test_result_t mshv_cleanup_context(void *context);
test_result_t mshv_create(struct mshv_fixture *f);
test_result_t mshv_create_configured(struct mshv_fixture *f, uint64_t flags, uint64_t features);
test_result_t mshv_check_fd(int fd, const char *operation, ...)
    __attribute__((format(printf, 2, 3)));
test_result_t mshv_close(int *fd, const char *operation);
test_result_t mshv_cleanup(struct mshv_fixture *f);
test_result_t mshv_set_gprs(struct mshv_fixture *f, unsigned count, uint64_t seed);
test_result_t mshv_check_gprs(struct mshv_fixture *f, unsigned count, uint64_t seed);
test_result_t mshv_roundtrip(struct mshv_fixture *f, unsigned count, uint64_t seed);
test_result_t mshv_get_registers(int fd, uint32_t vp_index, const uint32_t *names,
                                 union hv_register_value *values, unsigned count);
test_result_t mshv_set_registers(int fd, uint32_t vp_index,
                                 const struct hv_register_assoc *regs, unsigned count);
test_result_t mshv_set_long_mode(struct mshv_fixture *f, uint64_t cr3);
test_result_t mshv_reject_register_write(int fd, uint32_t vp_index,
                                         const struct hv_register_assoc *reg);
test_result_t mshv_check_segment_value(uint32_t name,
                                       const struct hv_x64_segment_register *expected,
                                       const struct hv_x64_segment_register *actual);
test_result_t mshv_query_cpuid(struct mshv_fixture *f, uint32_t function,
                               struct mshv_get_vp_cpuid_values *args);
test_result_t mshv_create_paging_fixture(struct mshv_fixture *f,
                                        struct mshv_paging_fixture *tables, uint8_t flags);
test_result_t mshv_release_page_tables(struct mshv_fixture *f,
                                       struct mshv_paging_fixture *tables);
void mshv_reset_page_tables(struct mshv_paging_fixture *tables);
test_result_t mshv_expect_translation(struct mshv_fixture *f, enum mshv_translation_path path,
                                      uint64_t gva, uint64_t flags,
                                      enum hv_translate_gva_result_code expected,
                                      uint64_t expected_gpa);
test_result_t mshv_check_translation(struct mshv_fixture *f, uint64_t gva, uint64_t flags,
                                     enum hv_translate_gva_result_code expected,
                                     uint64_t expected_gpa);
test_result_t mshv_expect_hvcall(int fd, struct mshv_root_hvcall *args,
                                 const char *operation, enum mshv_hvcall_expectation expected);
test_result_t mshv_expect_ioctl(int fd, unsigned long request, void *arg,
                              const char *operation, int expected_errno);

#endif
