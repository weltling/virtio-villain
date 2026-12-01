/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>

#include "mshv/mshv.h"

static int types[4096], indices[4096], owners[4096], next_fd = 20, open_fds;
static int references, calls, fail_at, corrupt_read, close_failure;
static int opens, fail_open_at, closes, fail_close_at, fd_checks, fail_fd_at;
static int shared_registers, corrupt_release, release_corruptions;
static int break_release, release_breaks;
static struct rlimit mock_limit = {4096, 4096};
static int get_limits, set_limits, fail_get_limit, fail_set_limit_at;
static int partition_rejections, vp_rejections, damage_unwind, retain_failed_vp;
static int unexpected_creation;
static int corrupt_high, corrupt_xmm, shared_vps, wrong_index;
static int accept_bad_write, missing_hv_status, short_reps;
static int corrupt_cpuid, corrupt_translation, corrupt_synic;
enum mock_register_path {
    MOCK_REGISTER_HVCALL,
    MOCK_REGISTER_IOCTL,
};
static enum mock_register_path register_fault_path;
static uint32_t register_fault_name;
static unsigned register_corruption, corrupt_identity;
static int nonzero_guest_os_id;
static int alias_segments, alias_tables, poison_reserved_readback;
static int accept_segment_reserved, accept_segment_limit, corrupt_rejected_segment;
static int accept_unknown_register, wrong_register_status, corrupt_rejected_name;
enum mock_vp_run_fault {
    MOCK_RUN_CORRECT,
    MOCK_RUN_NO_MARKER,
    MOCK_RUN_WRONG_FLAGS,
    MOCK_RUN_WRONG_PORT,
    MOCK_RUN_WRONG_VP,
    MOCK_RUN_WRONG_RIP,
    MOCK_RUN_SHORT_IO,
    MOCK_RUN_WRONG_ACCESS,
    MOCK_RUN_CONTROL_INVALID,
    MOCK_RUN_ENTRY_ERRNO,
    MOCK_RUN_INVALID_EXECUTES,
    MOCK_RUN_INVALID_UNRECOVERABLE,
    MOCK_RUN_SHORT_INVALID,
    MOCK_RUN_INVALID_WRONG_VP,
    MOCK_RUN_INVALID_WRITES_MARKER,
};
static enum mock_vp_run_fault run_fault;
static int defer_rflags, run_calls, invalid_run_calls, rflags_repairs;
enum mock_translation_fault {
    MOCK_TRANSLATE_CORRECT,
    MOCK_TRANSLATE_REQUIRE_PAGING,
    MOCK_TRANSLATE_IGNORE_BIT_UPDATES,
    MOCK_TRANSLATE_UPDATE_UNREQUESTED_BITS,
    MOCK_TRANSLATE_DIRTY_READ,
    MOCK_TRANSLATE_LEAF_ACCESSED_ONLY,
    MOCK_TRANSLATE_NO_DIRTY,
    MOCK_TRANSLATE_IGNORE_NX,
    MOCK_TRANSLATE_NX_BLOCKS_READ,
    MOCK_TRANSLATE_ACCEPT_RESERVED_NX,
    MOCK_TRANSLATE_ALIAS_INVALID_GVA,
    MOCK_TRANSLATE_MISSING_AS_NOT_PRESENT,
    MOCK_TRANSLATE_WRONG_FAULT_GPA,
};
static enum mock_translation_fault translation_fault;
static enum mshv_translation_path translation_fault_path;
static uint32_t child_cpuid_extended_max = MSHV_X86_CPUID_EXTENDED_FEATURES;
static int child_nx = 1;
static pthread_mutex_t mock_lock = PTHREAD_MUTEX_INITIALIZER;
static int fd_flags = FD_CLOEXEC;
static struct mock_partition {
    int references;
    int initialized;
    int broken;
    int vp_created[2];
    uint64_t values[2][5];
    union hv_register_value xmm[2][2], segments[2][8], tables[2][2];
    uint64_t rflags[2], rip[2], cr0[2], cr3[2], cr4[2], efer[2], features, flags;
    uint64_t guest_os_id;
    int io_intercept;
    uint16_t io_port;
    struct mshv_user_mem_region memory;
} partitions[2];
static unsigned cpuid_ecx = HYPERV_HYPERVISOR_PRESENT_BIT;
static unsigned cpuid_max = HYPERV_CPUID_FEATURES;
static unsigned cpuid_interface = MSHV_HYPERV_INTERFACE_HV1_SIGNATURE;
static unsigned cpuid_privileges = HV_CREATE_PARTITIONS;

void mshv_test_cpuid(unsigned leaf, unsigned *eax, unsigned *ebx,
                     unsigned *ecx, unsigned *edx)
{
    *eax = *ebx = *ecx = *edx = 0;
    switch (leaf) {
    case MSHV_X86_CPUID_FEATURES:
        *ecx = cpuid_ecx;
        break;
    case HYPERV_CPUID_VENDOR_AND_MAX_FUNCTIONS:
        *eax = cpuid_max;
        break;
    case HYPERV_CPUID_INTERFACE:
        *eax = cpuid_interface;
        break;
    case HYPERV_CPUID_FEATURES:
        *ebx = cpuid_privileges;
        break;
    default:
        assert(0);
    }
}

static int allocate(int type, int index, int owner)
{
    assert(next_fd < 4096);
    int fd = next_fd++;
    types[fd] = type;
    indices[fd] = index;
    owners[fd] = owner;
    ++open_fds;
    return fd;
}

static int mock_open(const char *path, int flags)
{
    assert(!strcmp(path, "/dev/mshv"));
    assert(flags == (O_RDWR | O_CLOEXEC));
    if (++opens == fail_open_at) {
        errno = EACCES;
        return -1;
    }
    if (mock_limit.rlim_cur == 0) {
        errno = EMFILE;
        return -1;
    }
    return allocate(1, 0, -1);
}

static int mock_fcntl(int fd, int command)
{
    assert(types[fd] && command == F_GETFD);
    if (++fd_checks == fail_fd_at) {
        errno = EBADF;
        return -1;
    }
    if (fd_flags < 0)
        errno = EBADF;
    return fd_flags;
}

static int mock_close(int fd)
{
    assert(types[fd]);
    if (types[fd] != 1) {
        struct mock_partition *partition = &partitions[owners[fd]];
        assert(references > 0 && partition->references > 0);
        --references;
        if (--partition->references == 0) {
            memset(partition, 0, sizeof(*partition));
            for (unsigned i = 0; break_release &&
                 i < sizeof(partitions) / sizeof(partitions[0]); ++i) {
                if (partitions[i].references) {
                    partitions[i].broken = 1;
                    ++release_breaks;
                }
            }
            if (corrupt_release) {
                for (unsigned i = 0; i < sizeof(partitions) / sizeof(partitions[0]); ++i) {
                    if (partitions[i].references) {
                        partitions[i].values[0][0] ^= 1;
                        ++release_corruptions;
                    }
                }
            }
        }
    }
    types[fd] = 0;
    --open_fds;
    ++closes;
    if (close_failure || closes == fail_close_at) {
        close_failure = 0;
        errno = EINTR;
        return -1;
    }
    return 0;
}

static int reject(int error)
{
    errno = error;
    return -1;
}

static int is_device_request(unsigned long req)
{
    return req == MSHV_CREATE_PARTITION || req == MSHV_ROOT_HVCALL;
}

static int is_vp_request(unsigned long req)
{
    switch (req) {
    case MSHV_RUN_VP:
    case MSHV_GET_VP_STATE:
    case MSHV_SET_VP_STATE:
    case MSHV_TRANSLATE_GVA:
    case MSHV_GET_VP_REGISTERS:
    case MSHV_SET_VP_REGISTERS:
    case MSHV_VP_REGISTER_INTERCEPT_RESULT:
    case MSHV_GET_VP_CPUID_VALUES:
    case MSHV_READ_GPA:
    case MSHV_WRITE_GPA:
    case MSHV_ROOT_HVCALL:
        return 1;
    default:
        return 0;
    }
}

static int is_snp_partition_request(unsigned long req)
{
    switch (req) {
    case MSHV_MODIFY_GPA_HOST_ACCESS:
    case MSHV_IMPORT_ISOLATED_PAGES:
    case MSHV_COMPLETE_ISOLATED_IMPORT:
    case MSHV_ISSUE_PSP_GUEST_REQUEST:
    case MSHV_SEV_SNP_AP_CREATE:
        return 1;
    default:
        return 0;
    }
}

static int is_partition_request(unsigned long req)
{
    if (is_snp_partition_request(req))
        return 1;
    switch (req) {
    case MSHV_INITIALIZE_PARTITION:
    case MSHV_CREATE_VP:
    case MSHV_SET_GUEST_MEMORY:
    case MSHV_IRQFD:
    case MSHV_IOEVENTFD:
    case MSHV_SET_MSI_ROUTING:
    case MSHV_GET_GPAP_ACCESS_BITMAP:
    case MSHV_CREATE_DEVICE:
    case MSHV_GET_GPAP_RANGE_ACCESS:
    case MSHV_SCRUB_PARTITION:
    case MSHV_INSTALL_INTERCEPT:
    case MSHV_ASSERT_INTERRUPT:
    case MSHV_SET_PARTITION_PROPERTY:
    case MSHV_GET_PARTITION_PROPERTY:
    case MSHV_SIGNAL_EVENT_DIRECT:
    case MSHV_POST_MESSAGE_DIRECT:
    case MSHV_REGISTER_DELIVERABILITY_NOTIFICATIONS:
    case MSHV_ROOT_HVCALL:
        return 1;
    default:
        return 0;
    }
}

static int access_register(struct mock_partition *partition, unsigned index,
                            struct hv_register_assoc *reg, int set, enum mock_register_path path)
{
    unsigned state_index = shared_vps ? 0 : index;
    uint64_t *scalar = NULL;
    union hv_register_value *wide = NULL;
    int segment = reg->name >= MSHV_ES && reg->name <= MSHV_TR;
    int table = reg->name == MSHV_IDTR || reg->name == MSHV_GDTR;
    if (reg->name >= MSHV_RAX && reg->name <= MSHV_RSP)
        scalar = &partition->values[state_index][reg->name - MSHV_RAX];
    else if (reg->name == MSHV_XMM0 || reg->name == MSHV_XMM1)
        wide = &partition->xmm[state_index][reg->name - MSHV_XMM0];
    else if (segment)
        wide = &partition->segments[state_index][alias_segments ? 0 : reg->name - MSHV_ES];
    else if (table)
        wide = &partition->tables[state_index][alias_tables ? 0 : reg->name - MSHV_IDTR];
    else {
        switch (reg->name) {
        case MSHV_VP_INDEX:
            if (set)
                return accept_bad_write == 1 ? 0 : reject(EINVAL);
            reg->value = (union hv_register_value){.reg64 = index + wrong_index};
            return 0;
        case MSHV_RFLAGS:
            if (set && reg->value.reg64 == 2 && partition->rflags[state_index] == 0)
                ++rflags_repairs;
            if (set && (!(reg->value.reg64 & 2) || (reg->value.reg64 & 8)) &&
                !accept_bad_write && !defer_rflags)
                return reject(EINVAL);
            scalar = &partition->rflags[state_index];
            break;
        case MSHV_RIP:
            scalar = &partition->rip[state_index];
            break;
        case MSHV_CR0:
            scalar = &partition->cr0[state_index];
            break;
        case MSHV_CR3:
            scalar = &partition->cr3[state_index];
            break;
        case MSHV_CR4:
            scalar = &partition->cr4[state_index];
            break;
        case MSHV_EFER:
            scalar = &partition->efer[state_index];
            break;
        case MSHV_GUEST_OS_ID:
            assert(partition->features & MSHV_HV_FEATURE_HYPERCALL_REGS);
            scalar = &partition->guest_os_id;
            break;
        default:
            if (accept_unknown_register == (set ? 2 : 1)) {
                reg->value = (union hv_register_value){0};
                return 0;
            }
            if (corrupt_rejected_name)
                partition->values[state_index][MSHV_RSP - MSHV_RAX] ^= 1;
            return reject(EINVAL);
        }
    }
    if (set && segment) {
        const struct hv_x64_segment_register *value = &reg->value.segment;
        if (((value->attributes & MSHV_SEGMENT_RESERVED_ATTRIBUTES) && !accept_segment_reserved) ||
            (!(value->attributes & MSHV_SEGMENT_LONG) && (value->attributes & MSHV_SEGMENT_GRANULARITY) &&
             (value->limit & MSHV_GVA_PAGE_MASK) != MSHV_GVA_PAGE_MASK && !accept_segment_limit)) {
            if (corrupt_rejected_segment)
                wide->segment.base ^= 1;
            return reject(EINVAL);
        }
    }
    int fault = reg->name == register_fault_name && path == register_fault_path;
    if (set && fault && register_corruption == 5)
        return 0;
    if (set) {
        if (scalar)
            *scalar = reg->value.reg64;
        else
            *wide = reg->value;
    } else {
        if (scalar)
            reg->value = (union hv_register_value){.reg64 = *scalar};
        else
            reg->value = *wide;
        if (reg->name >= MSHV_RAX && reg->name <= MSHV_RSP) {
            reg->value.reg64 ^= corrupt_read;
            reg->value.words[1] = corrupt_high;
        }
        if (corrupt_xmm && (reg->name == MSHV_XMM0 || reg->name == MSHV_XMM1))
            reg->value.words[1] = 0;
        if (reg->name == MSHV_GUEST_OS_ID)
            reg->value.reg64 ^= nonzero_guest_os_id;
        if (segment) {
            if (poison_reserved_readback)
                reg->value.segment.attributes |= MSHV_SEGMENT_RESERVED_ATTRIBUTES;
            if (fault) {
                switch (register_corruption) {
                case 1:
                    reg->value.segment.base ^= 1;
                    break;
                case 2:
                    reg->value.segment.limit ^= 1;
                    break;
                case 3:
                    reg->value.segment.selector ^= 8;
                    break;
                case 4:
                    reg->value.segment.attributes ^= 0x1000;
                    break;
                case 6:
                    reg->value.segment.base &= UINT32_MAX;
                    break;
                }
            }
        } else if (table) {
            if (poison_reserved_readback) {
                for (unsigned i = 0; i < 3; ++i)
                    reg->value.table.padding[i] = 0xa5a5;
            }
            if (fault) {
                if (register_corruption == 1)
                    reg->value.table.base ^= 1;
                else if (register_corruption == 2)
                    reg->value.table.limit ^= 1;
                else if (register_corruption == 6)
                    reg->value.table.base &= UINT32_MAX;
            }
        }
    }
    return 0;
}

static enum hv_translate_gva_result_code translate_page(struct mock_partition *partition,
                                                        uint64_t gva_page, uint64_t flags,
                                                        uint64_t *gpa_page,
                                                        enum mshv_translation_path path)
{
    enum mock_translation_fault fault = path == translation_fault_path ?
                                         translation_fault : MOCK_TRANSLATE_CORRECT;
    if (!(partition->cr0[0] & UINT64_C(0x80000000))) {
        if (fault == MOCK_TRANSLATE_REQUIRE_PAGING)
            return HV_TRANSLATE_GVA_GPA_UNMAPPED;
        *gpa_page = gva_page;
        return HV_TRANSLATE_GVA_SUCCESS;
    }
    assert(partition->memory.size);
    assert(partition->cr4[0] & 0x20);
    assert((partition->efer[0] & 0x500) == 0x500);
    const unsigned shifts[] = {39, 30, 21, 12};
    uint64_t table = partition->cr3[0];
    uint64_t base = partition->memory.guest_pfn * MSHV_HV_PAGE_SIZE;
    uint64_t gva = gva_page * MSHV_HV_PAGE_SIZE;
    uint64_t high = gva >> 48;
    if (fault != MOCK_TRANSLATE_ALIAS_INVALID_GVA &&
        high != (gva & (UINT64_C(1) << 47) ? UINT64_C(0xffff) : 0))
        return HV_TRANSLATE_GVA_PAGE_NOT_PRESENT;
    int writable = 1, nx = 0;
    int update_bits = !!(flags & HV_TRANSLATE_GVA_SET_PAGE_TABLE_BITS);
    if (fault == MOCK_TRANSLATE_IGNORE_BIT_UPDATES)
        update_bits = 0;
    if (fault == MOCK_TRANSLATE_UPDATE_UNREQUESTED_BITS)
        update_bits = 1;
    for (unsigned level = 0; level < sizeof(shifts) / sizeof(shifts[0]); ++level) {
        if (table < base || table - base >= partition->memory.size) {
            *gpa_page = table / MSHV_HV_PAGE_SIZE + (fault == MOCK_TRANSLATE_WRONG_FAULT_GPA);
            return fault == MOCK_TRANSLATE_MISSING_AS_NOT_PRESENT ?
                   HV_TRANSLATE_GVA_PAGE_NOT_PRESENT : HV_TRANSLATE_GVA_GPA_UNMAPPED;
        }
        uint64_t offset = table - base + ((gva >> shifts[level]) & 511) * sizeof(uint64_t);
        assert(offset + sizeof(uint64_t) <= partition->memory.size);
        uint64_t *entry = (uint64_t *)(uintptr_t)
            (partition->memory.userspace_addr + offset);
        if (!(*entry & MSHV_PTE_PRESENT))
            return corrupt_translation == 3 ? HV_TRANSLATE_GVA_PRIVILEGE_VIOLATION :
                                             HV_TRANSLATE_GVA_PAGE_NOT_PRESENT;
        if ((*entry & MSHV_PTE_NX) && !(partition->efer[0] & MSHV_X64_EFER_NXE) &&
            fault != MOCK_TRANSLATE_ACCEPT_RESERVED_NX)
            return HV_TRANSLATE_GVA_INVALID_PAGE_TABLE_FLAGS;
        writable &= !!(*entry & MSHV_PTE_WRITABLE);
        nx |= !!((*entry & MSHV_PTE_NX) && (partition->efer[0] & MSHV_X64_EFER_NXE));
        if (update_bits) {
            if (fault != MOCK_TRANSLATE_LEAF_ACCESSED_ONLY || level == MSHV_GVA_LEVELS - 1)
                *entry |= MSHV_PTE_ACCESSED;
            if (level == MSHV_GVA_LEVELS - 1 && fault != MOCK_TRANSLATE_NO_DIRTY &&
                ((flags & HV_TRANSLATE_GVA_VALIDATE_WRITE) || fault == MOCK_TRANSLATE_DIRTY_READ))
                *entry |= MSHV_PTE_DIRTY;
        }
        table = *entry & UINT64_C(0x000ffffffffff000);
    }
    if ((flags & HV_TRANSLATE_GVA_VALIDATE_WRITE) && !writable &&
        (partition->cr0[0] & UINT64_C(0x10000)))
        return HV_TRANSLATE_GVA_PRIVILEGE_VIOLATION;
    if (flags & HV_TRANSLATE_GVA_VALIDATE_EXECUTE)
        assert(partition->memory.flags & (1U << MSHV_SET_MEM_BIT_EXECUTABLE));
    if (nx && fault != MOCK_TRANSLATE_IGNORE_NX &&
        ((flags & HV_TRANSLATE_GVA_VALIDATE_EXECUTE) || fault == MOCK_TRANSLATE_NX_BLOCKS_READ))
        return HV_TRANSLATE_GVA_PRIVILEGE_VIOLATION;
    *gpa_page = table / MSHV_HV_PAGE_SIZE + (corrupt_translation == 2);
    return HV_TRANSLATE_GVA_SUCCESS;
}

static int mock_hvcall(int owner, struct mshv_root_hvcall *args)
{
    if (!args)
        return reject(EFAULT);
    assert(args->in_ptr && args->in_sz <= MSHV_HV_PAGE_SIZE &&
           args->out_sz <= MSHV_HV_PAGE_SIZE && args->status == 0);
    struct mock_partition *partition = &partitions[owner];
    if (args->code == HVCALL_SET_PARTITION_PROPERTY) {
        const struct hv_input_set_partition_property *input = (const void *)(uintptr_t)args->in_ptr;
        assert(args->in_sz == sizeof(*input) && !args->reps && !partition->initialized);
        if (input->property_code == HV_PARTITION_PROPERTY_SYNTHETIC_PROC_FEATURES) {
            if (input->property_value & MSHV_HV_FEATURE_SYNIC)
                assert(partition->flags & (1U << MSHV_PT_BIT_LAPIC));
            partition->features = input->property_value;
        } else {
            assert(input->property_code == HV_PARTITION_PROPERTY_PRIVILEGE_FLAGS &&
                   input->property_value == 0);
        }
        return 0;
    }
    if (args->code == HVCALL_TRANSLATE_VIRTUAL_ADDRESS) {
        const struct hv_input_translate_gva *input = (const void *)(uintptr_t)args->in_ptr;
        struct hv_output_translate_gva *output = (void *)(uintptr_t)args->out_ptr;
        assert(args->in_sz == sizeof(*input) && args->out_sz == sizeof(*output));
        output->result = translate_page(partition, input->gva_page, input->flags,
                                        &output->gpa_page, MSHV_TRANSLATE_HVCALL);
        return 0;
    }
    assert(args->code == HVCALL_GET_VP_REGISTERS || args->code == HVCALL_SET_VP_REGISTERS);
    const struct hv_vp_register_header *header = (const void *)(uintptr_t)args->in_ptr;
    assert(header->vp_index < 2 && partition->vp_created[header->vp_index]);
    const void *elements = (const char *)header + sizeof(*header);
    unsigned count = args->reps;
    args->reps = 0;
    for (unsigned i = 0; i < count; ++i) {
        struct hv_register_assoc reg;
        int set = args->code == HVCALL_SET_VP_REGISTERS;
        if (set)
            reg = ((const struct hv_register_assoc *)elements)[i];
        else
            reg = (struct hv_register_assoc){.name = ((const uint32_t *)elements)[i]};
        if (access_register(partition, header->vp_index, &reg, set, MOCK_REGISTER_HVCALL)) {
            args->status = missing_hv_status ? 0 :
                           wrong_register_status ? 0x50 : HV_STATUS_INVALID_PARAMETER;
            return -1;
        }
        if (!set)
            ((union hv_register_value *)(uintptr_t)args->out_ptr)[i] = reg.value;
        ++args->reps;
    }
    if (short_reps && count)
        --args->reps;
    return 0;
}

static void *guest_pointer(struct mock_partition *partition, uint64_t gva, size_t size)
{
    uint64_t page;
    assert((gva & MSHV_GVA_PAGE_MASK) + size <= MSHV_HV_PAGE_SIZE);
    assert(translate_page(partition, gva / MSHV_HV_PAGE_SIZE,
                           HV_TRANSLATE_GVA_SUPERVISOR_ACCESS | HV_TRANSLATE_GVA_VALIDATE_READ,
                           &page, MSHV_TRANSLATE_HVCALL) == HV_TRANSLATE_GVA_SUCCESS);
    uint64_t offset = (page - partition->memory.guest_pfn) * MSHV_HV_PAGE_SIZE |
                       (gva & MSHV_GVA_PAGE_MASK);
    assert(offset + size <= partition->memory.size);
    return (void *)(uintptr_t)(partition->memory.userspace_addr + offset);
}

static int mock_run_legacy(struct mock_partition *partition, struct mshv_run_vp *args)
{
    const struct hv_x64_segment_register *cs = &partition->segments[0][MSHV_CS - MSHV_ES].segment;
    assert(partition->cr0[0] == 0x10033 && partition->cr4[0] == 0 && partition->efer[0] == 0);
    assert(partition->rip[0] == 0 && cs->base == 0x20000);
    assert(partition->rflags[0] == 2 && cs->attributes == 0xc09b);
    assert(partition->memory.guest_pfn == 0x20 && partition->memory.size == MSHV_HV_PAGE_SIZE);
    uint8_t *code = (void *)(uintptr_t)partition->memory.userspace_addr;
    uint32_t address, value;
    memcpy(&address, code + 2, sizeof(address));
    memcpy(&value, code + 6, sizeof(value));
    assert(code[0] == 0xc7 && code[1] == 0x05 && code[10] == 0xb0 &&
           code[11] == 0x5a && code[12] == 0xe6 && code[13] == 0x80 && code[14] == 0xf4);
    assert(address == 0x20100 && value == 0x564c494d);
    uint32_t *marker = (void *)(code + 0x100);
    ++run_calls;
    int invalid = cs->limit != 0x12345fff;
    invalid_run_calls += invalid;
    if (invalid && run_fault == MOCK_RUN_ENTRY_ERRNO)
        return reject(EIO);
    struct hv_message message = {0};
    if ((invalid && run_fault != MOCK_RUN_INVALID_EXECUTES) ||
        run_fault == MOCK_RUN_CONTROL_INVALID) {
        message.header.message_type = run_fault == MOCK_RUN_INVALID_UNRECOVERABLE ?
                                      HVMSG_UNRECOVERABLE_EXCEPTION : HVMSG_INVALID_VP_REGISTER_VALUE;
        message.header.payload_size = sizeof(struct hv_invalid_vp_register_message) -
                                      (run_fault == MOCK_RUN_SHORT_INVALID);
        struct hv_invalid_vp_register_message error = {
            .vp_index = run_fault == MOCK_RUN_INVALID_WRONG_VP,
        };
        memcpy(message.payload, &error, sizeof(error));
        if (run_fault == MOCK_RUN_INVALID_WRITES_MARKER)
            *marker = 1;
    } else {
        if (run_fault != MOCK_RUN_NO_MARKER)
            *marker = value;
        struct hv_x64_io_port_intercept_message io = {
            .header = {
                .vp_index = run_fault == MOCK_RUN_WRONG_VP,
                .instruction_length_cr8 = 2,
                .intercept_access_type = HV_INTERCEPT_ACCESS_WRITE -
                                         (run_fault == MOCK_RUN_WRONG_ACCESS),
                .cs = *cs,
                .rip = 12 + (run_fault == MOCK_RUN_WRONG_RIP),
                .rflags = 2 ^ (run_fault == MOCK_RUN_WRONG_FLAGS),
            },
            .port_number = 0x80 + (run_fault == MOCK_RUN_WRONG_PORT),
            .access_info = 1, .rax = 0x5a,
        };
        partition->rip[0] = io.header.rip;
        message.header.message_type = HVMSG_X64_IO_PORT_INTERCEPT;
        message.header.payload_size = sizeof(io) - (run_fault == MOCK_RUN_SHORT_IO);
        memcpy(message.payload, &io, sizeof(io));
    }
    memcpy(args->msg_buf, &message, sizeof(message));
    return 0;
}

static int mock_run_vp(int fd, struct mshv_run_vp *args)
{
    if (!args)
        return reject(EFAULT);
    struct mock_partition *partition = &partitions[owners[fd]];
    unsigned index = indices[fd];
    assert(index == 0 && partition->io_intercept && partition->io_port == 0x80);
    assert(partition->memory.flags & (1U << MSHV_SET_MEM_BIT_EXECUTABLE));
    if (!(partition->segments[index][MSHV_CS - MSHV_ES].segment.attributes & MSHV_SEGMENT_LONG))
        return mock_run_legacy(partition, args);
    assert(partition->rip[index] == MSHV_GVA_VIRTUAL_BASE);
    assert(partition->segments[index][MSHV_CS - MSHV_ES].segment.attributes & MSHV_SEGMENT_LONG);
    ++run_calls;
    int invalid = !(partition->rflags[index] & 2);
    invalid_run_calls += invalid;
    if (invalid && run_fault == MOCK_RUN_ENTRY_ERRNO)
        return reject(EIO);
    struct hv_message message = {0};
    if ((invalid && run_fault != MOCK_RUN_INVALID_EXECUTES) ||
        run_fault == MOCK_RUN_CONTROL_INVALID) {
        message.header.message_type = run_fault == MOCK_RUN_INVALID_UNRECOVERABLE ?
                                      HVMSG_UNRECOVERABLE_EXCEPTION : HVMSG_INVALID_VP_REGISTER_VALUE;
        message.header.payload_size = sizeof(struct hv_invalid_vp_register_message) -
                                      (run_fault == MOCK_RUN_SHORT_INVALID);
        struct hv_invalid_vp_register_message error = {
            .vp_index = index + (run_fault == MOCK_RUN_INVALID_WRONG_VP),
        };
        memcpy(message.payload, &error, sizeof(error));
        if (run_fault == MOCK_RUN_INVALID_WRITES_MARKER) {
            uint64_t *marker = guest_pointer(partition, MSHV_GVA_VIRTUAL_BASE + MSHV_HV_PAGE_SIZE + 8, 8);
            *marker = 1;
        }
    } else {
        const uint8_t *code = guest_pointer(partition, partition->rip[index], 37);
        assert(code[0] == 0x9c && code[1] == 0x58 &&
               code[2] == 0x48 && code[3] == 0xa3 &&
               code[12] == 0x48 && code[13] == 0xb8 &&
               code[22] == 0x48 && code[23] == 0xa3 &&
               code[32] == 0xb0 && code[34] == 0xe6 && code[35] == partition->io_port);
        uint64_t flags_gva, marker_gva, marker;
        memcpy(&flags_gva, code + 4, sizeof(flags_gva));
        memcpy(&marker, code + 14, sizeof(marker));
        memcpy(&marker_gva, code + 24, sizeof(marker_gva));
        uint64_t rsp = partition->values[index][MSHV_RSP - MSHV_RAX];
        assert(rsp == MSHV_GVA_VIRTUAL_BASE + 2 * MSHV_HV_PAGE_SIZE);
        uint64_t *stack = guest_pointer(partition, rsp - 8, 8);
        uint64_t *flags = guest_pointer(partition, flags_gva, 8);
        uint64_t *completion = guest_pointer(partition, marker_gva, 8);
        *stack = partition->rflags[index] | 2;
        *flags = *stack ^ (run_fault == MOCK_RUN_WRONG_FLAGS);
        if (run_fault != MOCK_RUN_NO_MARKER)
            *completion = marker;
        struct hv_x64_io_port_intercept_message io = {
            .header = {
                .vp_index = index + (run_fault == MOCK_RUN_WRONG_VP),
                .instruction_length_cr8 = 2,
                .intercept_access_type = HV_INTERCEPT_ACCESS_WRITE -
                                         (run_fault == MOCK_RUN_WRONG_ACCESS),
                .execution_state = 0x10,
                .cs = partition->segments[index][MSHV_CS - MSHV_ES].segment,
                .rip = partition->rip[index] + 34 + (run_fault == MOCK_RUN_WRONG_RIP),
                .rflags = *stack,
            },
            .port_number = partition->io_port + (run_fault == MOCK_RUN_WRONG_PORT),
            .access_info = 1,
            .instruction_byte_count = 2,
            .rax = (marker & ~UINT64_C(0xff)) | code[33],
        };
        partition->values[index][MSHV_RAX - MSHV_RAX] = io.rax;
        partition->rip[index] = io.header.rip;
        message.header.message_type = HVMSG_X64_IO_PORT_INTERCEPT;
        message.header.payload_size = sizeof(io) - (run_fault == MOCK_RUN_SHORT_IO);
        memcpy(message.payload, &io, sizeof(io));
    }
    memcpy(args->msg_buf, &message, sizeof(message));
    return 0;
}

static int mock_ioctl(int fd, unsigned long request, void *arg)
{
    if (fd < 0 || fd >= (int)(sizeof(types) / sizeof(types[0])) || !types[fd])
        return reject(EBADF);
    if (++calls == fail_at)
        return reject(EIO);
    if (types[fd] != 1 && partitions[owners[fd]].broken)
        return reject(EIO);

    if (types[fd] == 1) {
        if (!is_device_request(request))
            return reject(ENOTTY);
        if (request == MSHV_CREATE_PARTITION) {
            struct mshv_create_partition *args = arg;
            if (!args)
                return reject(EFAULT);
            if ((args->pt_flags & ~MSHV_PT_FLAGS_MASK) ||
                args->pt_isolation >= MSHV_PT_ISOLATION_COUNT)
                return reject(EINVAL);
            if (mock_limit.rlim_cur == 0 && unexpected_creation != 1) {
                ++partition_rejections;
                if (damage_unwind == 1)
                    partitions[0].values[0][0] ^= 1;
                return reject(EMFILE);
            }
            unsigned owner = 0;
            while (owner < sizeof(partitions) / sizeof(partitions[0]) &&
                   partitions[owner].references)
                ++owner;
            assert(owner < sizeof(partitions) / sizeof(partitions[0]));
            partitions[owner].references = 1;
            partitions[owner].initialized = 0;
            partitions[owner].flags = args->pt_flags;
            ++references;
            return allocate(2, 0, owner);
        }
        if (request == MSHV_ROOT_HVCALL) {
            if (!arg)
                return reject(EFAULT);
            return 0;
        }
        return reject(ENOTTY);
    }

    if (types[fd] == 2) {
        if (!is_partition_request(request))
            return reject(ENOTTY);
        if (is_snp_partition_request(request))
            return reject(EOPNOTSUPP);
        if (request == MSHV_INITIALIZE_PARTITION) {
            partitions[owners[fd]].initialized = 1;
            return 0;
        }
        if (request == MSHV_CREATE_VP) {
            struct mshv_create_vp *args = arg;
            if (!args)
                return reject(EFAULT);
            if (!partitions[owners[fd]].initialized)
                return reject(EIO);
            if (args->vp_index >= 256)
                return reject(EINVAL);
            struct mock_partition *partition = &partitions[owners[fd]];
            assert(args->vp_index < 2);
            if (partition->vp_created[args->vp_index])
                return reject(EEXIST);
            if (mock_limit.rlim_cur == 0 && unexpected_creation != 2) {
                ++vp_rejections;
                if (damage_unwind == 2)
                    partitions[0].values[0][0] ^= 1;
                if (retain_failed_vp)
                    partition->vp_created[args->vp_index] = 1;
                return reject(EMFILE);
            }
            partition->vp_created[args->vp_index] = 1;
            partition->rflags[args->vp_index] = 2;
            ++partition->references;
            ++references;
            return allocate(3, args->vp_index, owners[fd]);
        }
        if (request == MSHV_SET_GUEST_MEMORY) {
            if (!arg)
                return reject(EFAULT);
            struct mshv_user_mem_region *m = arg;
            if (!m->size || (m->size % 4096) || (m->userspace_addr % 4096) || (m->flags & ~0x07))
                return reject(EINVAL);
            partitions[owners[fd]].memory = *m;
            if (m->flags & (1U << MSHV_SET_MEM_BIT_UNMAP))
                partitions[owners[fd]].memory.size = 0;
            return 0;
        }
        if (request == MSHV_INSTALL_INTERCEPT) {
            if (!arg)
                return reject(EFAULT);
            struct mshv_install_intercept *intercept = arg;
            assert(intercept->access_type_mask ==
                   (HV_INTERCEPT_ACCESS_MASK_READ | HV_INTERCEPT_ACCESS_MASK_WRITE));
            assert(intercept->intercept_type == HV_INTERCEPT_TYPE_X64_IO_PORT &&
                   intercept->intercept_parameter <= UINT16_MAX);
            partitions[owners[fd]].io_intercept = 1;
            partitions[owners[fd]].io_port = intercept->intercept_parameter;
            return 0;
        }
        if (request == MSHV_IRQFD) {
            if (!arg)
                return reject(EFAULT);
            struct mshv_user_irqfd *irq = arg;
            if (irq->flags & ~0x03)
                return reject(EINVAL);
            if (irq->fd < 0)
                return reject(EBADF);
            return 0;
        }
        if (request == MSHV_IOEVENTFD) {
            if (!arg)
                return reject(EFAULT);
            struct mshv_user_ioeventfd *io = arg;
            if (io->flags & ~0x07)
                return reject(EINVAL);
            if (io->len != 1 && io->len != 2 && io->len != 4 && io->len != 8)
                return reject(EINVAL);
            return 0;
        }
        if (request == MSHV_ROOT_HVCALL)
            return mock_hvcall(owners[fd], arg);
        if (!arg && request != MSHV_SCRUB_PARTITION)
            return reject(EFAULT);
        return 0;
    }

    assert(types[fd] == 3);
    if (!is_vp_request(request))
        return reject(ENOTTY);
    if (request == MSHV_RUN_VP)
        return mock_run_vp(fd, arg);
    if (request == MSHV_GET_VP_STATE || request == MSHV_SET_VP_STATE) {
        if (!arg)
            return reject(EFAULT);
        struct mshv_get_set_vp_state *s = arg;
        if (s->type >= 5 || !s->buf_sz || (s->buf_sz % 4096) || (s->buf_ptr % 4096))
            return reject(EINVAL);
        if (s->type == MSHV_VP_STATE_SIMP || s->type == MSHV_VP_STATE_SIEFP) {
            uint8_t *page = (void *)(uintptr_t)s->buf_ptr;
            memset(page, 0, MSHV_HV_PAGE_SIZE);
            if (corrupt_synic == 1)
                page[MSHV_HV_PAGE_SIZE - 1] = 1;
            s->buf_sz = MSHV_HV_PAGE_SIZE - (corrupt_synic == 2);
        }
        return 0;
    }
    if (request == MSHV_GET_VP_CPUID_VALUES) {
        if (!arg)
            return reject(EFAULT);
        struct mshv_get_vp_cpuid_values *cpuid = arg;
        uint64_t features = partitions[owners[fd]].features;
        cpuid->eax = cpuid->ebx = cpuid->ecx = cpuid->edx = 0;
        switch (cpuid->function) {
        case HYPERV_CPUID_SYSTEM_IDENTITY:
            cpuid->eax = !!(corrupt_identity & 1);
            cpuid->ebx = !!(corrupt_identity & 2);
            cpuid->ecx = !!(corrupt_identity & 4);
            cpuid->edx = !!(corrupt_identity & 8);
            break;
        case MSHV_X86_CPUID_EXTENDED_MAX:
            cpuid->eax = child_cpuid_extended_max;
            break;
        case MSHV_X86_CPUID_EXTENDED_FEATURES:
            cpuid->edx = child_nx ? MSHV_X86_CPUID_NX : 0;
            break;
        case MSHV_X86_CPUID_FEATURES:
            if ((features & MSHV_HV_FEATURE_HYPERVISOR_PRESENT) && corrupt_cpuid != 3)
                cpuid->ecx = HYPERV_HYPERVISOR_PRESENT_BIT;
            break;
        case HYPERV_CPUID_VENDOR_AND_MAX_FUNCTIONS:
            cpuid->eax = corrupt_cpuid == 4 ? HYPERV_CPUID_INTERFACE : HYPERV_CPUID_IMPLEMENTATION_LIMITS;
            break;
        case HYPERV_CPUID_INTERFACE:
            cpuid->eax = MSHV_HYPERV_INTERFACE_HV1_SIGNATURE ^ (corrupt_cpuid == 1);
            break;
        case HYPERV_CPUID_FEATURES:
            cpuid->eax = features & MSHV_HV_FEATURE_VP_INDEX ? MSHV_HV_CPUID_ACCESS_VP_INDEX : 0;
            if (corrupt_cpuid == 2)
                cpuid->eax ^= MSHV_HV_CPUID_ACCESS_VP_INDEX;
            if (corrupt_cpuid == 5)
                cpuid->ebx = HV_CREATE_PARTITIONS;
            break;
        default:
            assert(0);
        }
        return 0;
    }
    if (request == MSHV_ROOT_HVCALL)
        return mock_hvcall(owners[fd], arg);
    if (request == MSHV_TRANSLATE_GVA) {
        if (!arg)
            return reject(EFAULT);
        struct mshv_translate_gva *translate = arg;
        uint64_t page = 0;
        enum hv_translate_gva_result_code result =
            translate_page(&partitions[owners[fd]], translate->gva / MSHV_HV_PAGE_SIZE,
                            translate->flags, &page, MSHV_TRANSLATE_IOCTL);
        if (result == HV_TRANSLATE_GVA_GPA_UNMAPPED)
            return reject(EFAULT);
        *translate->result = result;
        *translate->gpa = page * MSHV_HV_PAGE_SIZE |
                          ((translate->gva & UINT64_C(0xfff)) ^ (corrupt_translation == 1));
        return 0;
    }
    if (request == MSHV_GET_VP_REGISTERS || request == MSHV_SET_VP_REGISTERS) {
        struct mshv_vp_registers *args = arg;
        if (!args)
            return reject(EFAULT);
        if (args->count > MSHV_VP_MAX_REGISTERS)
            return reject(EINVAL);
        if (!args->regs)
            return reject(EFAULT);
        struct mock_partition *partition = &partitions[shared_registers ? 0 : owners[fd]];
        for (unsigned i = 0; i < args->count; ++i) {
            struct hv_register_assoc *reg = &args->regs[i];
            if (request == MSHV_SET_VP_REGISTERS &&
                (reg->name == MSHV_EXPLICIT_SUSPEND || reg->name == MSHV_INTERCEPT_SUSPEND))
                return reject(EINVAL);
            if (access_register(partition, indices[fd], reg, request == MSHV_SET_VP_REGISTERS,
                                 MOCK_REGISTER_IOCTL))
                return -1;
        }
        return 0;
    }
    if (!arg && request != MSHV_RUN_VP)
        return reject(EFAULT);
    return 0;
}

int __wrap_open(const char *path, int flags, ...)
{
    pthread_mutex_lock(&mock_lock);
    int rc = mock_open(path, flags);
    pthread_mutex_unlock(&mock_lock);
    return rc;
}

int __wrap_fcntl(int fd, int command, ...)
{
    pthread_mutex_lock(&mock_lock);
    int rc = mock_fcntl(fd, command);
    pthread_mutex_unlock(&mock_lock);
    return rc;
}

int __wrap_close(int fd)
{
    pthread_mutex_lock(&mock_lock);
    int rc = mock_close(fd);
    pthread_mutex_unlock(&mock_lock);
    return rc;
}

int __wrap_ioctl(int fd, unsigned long request, ...)
{
    va_list ap;
    va_start(ap, request);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    pthread_mutex_lock(&mock_lock);
    int rc = mock_ioctl(fd, request, arg);
    pthread_mutex_unlock(&mock_lock);
    return rc;
}

int __wrap_getrlimit(int resource, struct rlimit *limit)
{
    assert(resource == RLIMIT_NOFILE);
    ++get_limits;
    if (fail_get_limit)
        return reject(EIO);
    *limit = mock_limit;
    return 0;
}

int __wrap_setrlimit(int resource, const struct rlimit *limit)
{
    assert(resource == RLIMIT_NOFILE);
    assert((limit->rlim_cur == 0 || limit->rlim_cur == 4096) && limit->rlim_max == 4096);
    if (++set_limits == fail_set_limit_at)
        return reject(EIO);
    mock_limit = *limit;
    return 0;
}

static test_result_t execute(const struct rig_test_entry *test)
{
    struct mshv_fixture f;
    assert(open_fds == 0 && references == 0);
    next_fd = 20;
    calls = opens = closes = fd_checks = run_calls = 0;
    invalid_run_calls = rflags_repairs = 0;
    get_limits = set_limits = partition_rejections = vp_rejections = 0;
    mshv_init_context(&f);
    test_result_t result = test->fn(&f);
    if (mshv_cleanup_context(&f) != TEST_PASS)
        result = TEST_FAIL;
    assert(open_fds == 0 && references == 0);
    assert(mock_limit.rlim_cur == 4096 && mock_limit.rlim_max == 4096);
    for (unsigned i = 0; i < sizeof(partitions) / sizeof(partitions[0]); ++i)
        assert(partitions[i].references == 0);
    return result;
}

static void check_ioctl_table(void)
{
    assert(mshv_ioctl_count == 34);
    unsigned routing_checks = 0, pointer_checks = 0;
    for (size_t i = 0; i < mshv_ioctl_count; ++i) {
        const struct mshv_ioctl_entry *entry = &mshv_ioctl_table[i];
        unsigned targets = 0;
        if (is_device_request(entry->request))
            targets |= MSHV_IOCTL_DEVICE;
        if (is_partition_request(entry->request))
            targets |= MSHV_IOCTL_PARTITION;
        if (is_vp_request(entry->request))
            targets |= MSHV_IOCTL_VP;
        assert(targets && entry->targets == targets);
        assert(_IOC_TYPE(entry->request) == MSHV_IOCTL);
        assert(!strncmp(entry->name, "MSHV_", 5));
        for (size_t j = 0; j < i; ++j) {
            assert(entry->request != mshv_ioctl_table[j].request);
            assert(strcmp(entry->name, mshv_ioctl_table[j].name));
        }
        int expected = EFAULT;
        if (is_snp_partition_request(entry->request))
            expected = EOPNOTSUPP;
        if (entry->request == MSHV_INITIALIZE_PARTITION ||
            entry->request == MSHV_SCRUB_PARTITION || entry->request == MSHV_RUN_VP)
            expected = 0;
        assert(entry->null_errno == expected);
        const unsigned all_targets[] = {MSHV_IOCTL_DEVICE, MSHV_IOCTL_PARTITION, MSHV_IOCTL_VP};
        for (size_t j = 0; j < sizeof(all_targets) / sizeof(all_targets[0]); ++j) {
            if (!(targets & all_targets[j]))
                ++routing_checks;
            else if (entry->null_errno)
                ++pointer_checks;
        }
    }
    assert(routing_checks == 66 && pointer_checks == 33);
}

static void check_preflight(void)
{
    int previous_calls = calls;
    cpuid_ecx = 0;
    assert(mshv_preflight() == -1);
    cpuid_ecx = HYPERV_HYPERVISOR_PRESENT_BIT;
    cpuid_max = HYPERV_CPUID_INTERFACE;
    assert(mshv_preflight() == -1);
    cpuid_max = HYPERV_CPUID_FEATURES;
    cpuid_interface = 0;
    assert(mshv_preflight() == -1);
    cpuid_interface = MSHV_HYPERV_INTERFACE_HV1_SIGNATURE;
    cpuid_privileges = 0;
    assert(mshv_preflight() == -1);
    cpuid_privileges = HV_CREATE_PARTITIONS | HV_ISOLATION;
    assert(mshv_preflight() == -1);
    assert(calls == previous_calls && open_fds == 0 && references == 0);
    cpuid_privileges = HV_CREATE_PARTITIONS;
    assert(mshv_preflight() == 0);
    assert(open_fds == 0 && references == 0);
    for (int step = 1; step <= 3; ++step) {
        calls = 0;
        fail_at = step;
        assert(mshv_preflight() == -1);
        assert(open_fds == 0 && references == 0);
    }
    fail_at = 0;
    close_failure = 1;
    assert(mshv_preflight() == -1);
    assert(open_fds == 0 && references == 0);
    assert(mshv_preflight() == 0);
    assert(open_fds == 0 && references == 0);
}

int main(void)
{
    check_ioctl_table();
    uint32_t signature = MSHV_HYPERV_INTERFACE_HV1_SIGNATURE;
    assert(!memcmp(&signature, "Hv#1", sizeof(signature)));
    assert(HYPERV_HYPERVISOR_PRESENT_BIT == UINT32_C(0x80000000));
    assert(HV_CREATE_PARTITIONS == UINT32_C(0x00000001));
    assert(HV_ISOLATION == UINT32_C(0x00400000));
    struct mshv_create_partition partition = {
        .pt_flags = 0xabc,
        .pt_isolation = UINT64_C(0x123456789abcdef0),
    };
    struct mshv_create_vp vp = {.vp_index = 7};
    errno = EACCES;
    assert(mshv_check_fd(-1,
                        "MSHV_CREATE_PARTITION flags=0x%" PRIx64 " isolation=0x%" PRIx64,
                        (uint64_t)partition.pt_flags,
                        (uint64_t)partition.pt_isolation) == TEST_FAIL);
    int fd = allocate(1, 0, -1);
    fd_flags = 0;
    assert(mshv_check_fd(fd, "MSHV_CREATE_VP index=%u", vp.vp_index) == TEST_FAIL);
    fd_flags = -1;
    assert(mshv_check_fd(fd, "MSHV_CREATE_VP index=%u", vp.vp_index) == TEST_FAIL);
    fd_flags = FD_CLOEXEC;
    assert(mshv_check_fd(fd, "MSHV_CREATE_VP index=%u", vp.vp_index) == TEST_PASS);
    assert(__wrap_close(fd) == 0);
    check_preflight();

    const struct rig_test_entry *lifecycle = NULL, *single = NULL, *negative = NULL;
    const struct rig_test_entry *isolation = NULL, *concurrent = NULL, *unwind = NULL;
    const char *tlfs_names[] = {
        "TL0001", "TL0002", "TL0003", "TL0004", "TL0005", "TL0006",
        "TL0007", "TL0008", "TL0009", "TL0010", "TL0011", "TL0012",
        "TL0013", "TL0014", "TL0015", "TL0016", "TL0017", "TL0018",
        "TL0019", "TL0020",
    };
    enum { TLFS_CASE_COUNT = sizeof(tlfs_names) / sizeof(tlfs_names[0]) };
    const struct rig_test_entry *tlfs[TLFS_CASE_COUNT] = {0};
    int tlfs_calls[TLFS_CASE_COUNT], tlfs_opens[TLFS_CASE_COUNT];
    int tlfs_closes[TLFS_CASE_COUNT], tlfs_fds[TLFS_CASE_COUNT];
    int isolation_calls = 0, isolation_opens = 0, isolation_closes = 0, isolation_fds = 0;
    int concurrent_opens = 0, concurrent_closes = 0, concurrent_fds = 0;
    int unwind_calls = 0, unwind_opens = 0, unwind_closes = 0, unwind_fds = 0;
    int unwind_limits = 0;
    for (const struct rig_test_entry *test = __start_mshv_registry;
         test < __stop_mshv_registry; ++test) {
        assert(execute(test) == TEST_PASS);
        for (unsigned i = 0; i < sizeof(tlfs) / sizeof(tlfs[0]); ++i) {
            if (!strcmp(test->name, tlfs_names[i])) {
                tlfs[i] = test;
                tlfs_calls[i] = calls;
                tlfs_opens[i] = opens;
                tlfs_closes[i] = closes;
                tlfs_fds[i] = fd_checks;
            }
        }
        if (!strcmp(test->name, "ML0001"))
            lifecycle = test;
        if (!strcmp(test->name, "MR0001"))
            single = test;
        if (!strcmp(test->name, "MR0003"))
            negative = test;
        if (!strcmp(test->name, "ML0008"))
            assert(calls == 3 + 66 + 2);
        if (!strcmp(test->name, "ML0010"))
            assert(calls == 3 + 33 + 2);
        if (!strcmp(test->name, "ML0005")) {
            isolation = test;
            isolation_calls = calls;
            isolation_opens = opens;
            isolation_closes = closes;
            isolation_fds = fd_checks;
        }
        if (!strcmp(test->name, "ML0006")) {
            concurrent = test;
            concurrent_opens = opens;
            concurrent_closes = closes;
            concurrent_fds = fd_checks;
        }
        if (!strcmp(test->name, "ML0007")) {
            unwind = test;
            unwind_calls = calls;
            unwind_opens = opens;
            unwind_closes = closes;
            unwind_fds = fd_checks;
            unwind_limits = set_limits;
            assert(get_limits == 1 && set_limits == 2049);
            assert(partition_rejections == 512 && vp_rejections == 512);
        }
    }
    assert(lifecycle && single && negative && isolation && concurrent && unwind);
    for (int step = 1; step <= 6; ++step) {
        calls = 0;
        fail_at = step;
        assert(execute(lifecycle) == TEST_FAIL);
    }
    fail_at = 0;
    corrupt_read = 1;
    assert(execute(single) == TEST_FAIL);
    corrupt_read = 0;
    close_failure = 1;
    assert(execute(lifecycle) == TEST_FAIL);
    const int negative_failures[] = {4, 10, 13, 19};
    for (unsigned i = 0; i < sizeof(negative_failures) / sizeof(negative_failures[0]); ++i) {
        calls = 0;
        fail_at = negative_failures[i];
        assert(execute(negative) == TEST_FAIL);
    }
    fail_at = 0;
    assert(execute(negative) == TEST_PASS);
    for (int step = 1; step <= isolation_calls; ++step) {
        fail_at = step;
        assert(execute(isolation) == TEST_FAIL);
    }
    fail_at = 0;
    for (int step = 1; step <= isolation_opens; ++step) {
        fail_open_at = step;
        assert(execute(isolation) == TEST_FAIL);
    }
    fail_open_at = 0;
    for (int step = 1; step <= isolation_fds; ++step) {
        fail_fd_at = step;
        assert(execute(isolation) == TEST_FAIL);
    }
    fail_fd_at = 0;
    for (int step = 1; step <= isolation_closes; ++step) {
        fail_close_at = step;
        assert(execute(isolation) == TEST_FAIL);
    }
    fail_close_at = 0;
    shared_registers = 1;
    assert(execute(isolation) == TEST_FAIL);
    shared_registers = 0;
    corrupt_release = 1;
    assert(execute(isolation) == TEST_FAIL);
    assert(release_corruptions == 1);
    corrupt_release = 0;
    assert(execute(isolation) == TEST_PASS);
    puts("mshv isolation mock checks passed");
    assert(concurrent_opens == 65 && concurrent_fds == 195 && concurrent_closes == 195);
    for (int step = 1; step <= 256; ++step) {
        fail_at = step;
        assert(execute(concurrent) == TEST_FAIL);
    }
    fail_at = 0;
    for (int step = 1; step <= concurrent_opens; ++step) {
        fail_open_at = step;
        assert(execute(concurrent) == TEST_FAIL);
    }
    fail_open_at = 0;
    for (int step = 1; step <= concurrent_fds; ++step) {
        fail_fd_at = step;
        assert(execute(concurrent) == TEST_FAIL);
    }
    fail_fd_at = 0;
    for (int step = 1; step <= concurrent_closes; ++step) {
        fail_close_at = step;
        assert(execute(concurrent) == TEST_FAIL);
    }
    fail_close_at = 0;
    break_release = 1;
    assert(execute(concurrent) == TEST_FAIL);
    assert(release_breaks >= 1);
    break_release = 0;
    corrupt_read = 1;
    assert(execute(concurrent) == TEST_FAIL);
    corrupt_read = 0;
    assert(execute(concurrent) == TEST_PASS);
    puts("mshv concurrency mock checks passed");
    /* Cover both failure bursts, successful retries and the final cycle. */
    for (int step = 1; step <= 64; ++step) {
        fail_at = step;
        assert(execute(unwind) == TEST_FAIL);
    }
    fail_at = unwind_calls;
    assert(execute(unwind) == TEST_FAIL);
    fail_at = 0;
    for (int step = 1; step <= unwind_opens; ++step) {
        fail_open_at = step;
        assert(execute(unwind) == TEST_FAIL);
    }
    fail_open_at = 0;
    for (int step = 1; step <= unwind_fds; ++step) {
        fail_fd_at = step;
        assert(execute(unwind) == TEST_FAIL);
    }
    fail_fd_at = 0;
    for (int step = 1; step <= unwind_closes; ++step) {
        fail_close_at = step;
        assert(execute(unwind) == TEST_FAIL);
    }
    fail_close_at = 0;
    fail_get_limit = 1;
    assert(execute(unwind) == TEST_FAIL);
    fail_get_limit = 0;
    for (int step = 1; step <= 32; ++step) {
        fail_set_limit_at = step;
        assert(execute(unwind) == TEST_FAIL);
    }
    for (int step = unwind_limits - 2; step <= unwind_limits; ++step) {
        fail_set_limit_at = step;
        assert(execute(unwind) == TEST_FAIL);
    }
    fail_set_limit_at = 0;
    for (int mode = 1; mode <= 2; ++mode) {
        damage_unwind = mode;
        assert(execute(unwind) == TEST_FAIL);
    }
    damage_unwind = 0;
    retain_failed_vp = 1;
    assert(execute(unwind) == TEST_FAIL);
    retain_failed_vp = 0;
    for (int mode = 1; mode <= 2; ++mode) {
        unexpected_creation = mode;
        assert(execute(unwind) == TEST_FAIL);
    }
    unexpected_creation = 0;
    assert(execute(unwind) == TEST_PASS);
    puts("mshv unwind mock checks passed");
    for (unsigned i = 0; i < sizeof(tlfs) / sizeof(tlfs[0]); ++i) {
        assert(tlfs[i]);
        for (int step = 1; step <= tlfs_calls[i]; ++step) {
            fail_at = step;
            assert(execute(tlfs[i]) == TEST_FAIL);
        }
        fail_at = 0;
        for (int step = 1; step <= tlfs_opens[i]; ++step) {
            fail_open_at = step;
            assert(execute(tlfs[i]) == TEST_FAIL);
        }
        fail_open_at = 0;
        for (int step = 1; step <= tlfs_fds[i]; ++step) {
            fail_fd_at = step;
            assert(execute(tlfs[i]) == TEST_FAIL);
        }
        fail_fd_at = 0;
        for (int step = 1; step <= tlfs_closes[i]; ++step) {
            fail_close_at = step;
            assert(execute(tlfs[i]) == TEST_FAIL);
        }
        fail_close_at = 0;
        assert(execute(tlfs[i]) == TEST_PASS);
    }
    corrupt_high = 1;
    assert(execute(tlfs[0]) == TEST_FAIL);
    corrupt_high = 0;
    corrupt_xmm = 1;
    assert(execute(tlfs[0]) == TEST_FAIL);
    corrupt_xmm = 0;
    short_reps = 1;
    assert(execute(tlfs[0]) == TEST_FAIL);
    short_reps = 0;
    for (int mode = 1; mode <= 2; ++mode) {
        accept_bad_write = mode;
        assert(execute(tlfs[1]) == TEST_FAIL);
    }
    accept_bad_write = 0;
    missing_hv_status = 1;
    assert(execute(tlfs[1]) == TEST_FAIL);
    missing_hv_status = 0;
    shared_vps = 1;
    assert(execute(tlfs[2]) == TEST_FAIL);
    shared_vps = 0;
    wrong_index = 1;
    assert(execute(tlfs[2]) == TEST_FAIL);
    wrong_index = 0;
    for (int mode = 1; mode <= 5; ++mode) {
        corrupt_cpuid = mode;
        assert(execute(tlfs[3]) == TEST_FAIL);
    }
    corrupt_cpuid = 0;
    for (int mode = 1; mode <= 3; ++mode) {
        corrupt_translation = mode;
        assert(execute(tlfs[4]) == TEST_FAIL);
    }
    corrupt_translation = 0;
    for (int mode = 1; mode <= 2; ++mode) {
        corrupt_synic = mode;
        assert(execute(tlfs[5]) == TEST_FAIL);
    }
    corrupt_synic = 0;
    const enum mock_translation_fault bit_faults[] = {
        MOCK_TRANSLATE_IGNORE_BIT_UPDATES,
        MOCK_TRANSLATE_UPDATE_UNREQUESTED_BITS,
        MOCK_TRANSLATE_DIRTY_READ,
        MOCK_TRANSLATE_LEAF_ACCESSED_ONLY,
        MOCK_TRANSLATE_NO_DIRTY,
    };
    for (enum mshv_translation_path path = MSHV_TRANSLATE_HVCALL; path < MSHV_TRANSLATE_PATH_COUNT; ++path) {
        translation_fault_path = path;
        translation_fault = MOCK_TRANSLATE_REQUIRE_PAGING;
        assert(execute(tlfs[6]) == TEST_FAIL);
        for (unsigned i = 0; i < sizeof(bit_faults) / sizeof(bit_faults[0]); ++i) {
            translation_fault = bit_faults[i];
            assert(execute(tlfs[7]) == TEST_FAIL);
        }
        translation_fault = MOCK_TRANSLATE_IGNORE_NX;
        assert(execute(tlfs[8]) == TEST_FAIL);
        translation_fault = MOCK_TRANSLATE_NX_BLOCKS_READ;
        assert(execute(tlfs[8]) == TEST_FAIL);
        translation_fault = MOCK_TRANSLATE_ACCEPT_RESERVED_NX;
        assert(execute(tlfs[9]) == TEST_FAIL);
        translation_fault = MOCK_TRANSLATE_ALIAS_INVALID_GVA;
        assert(execute(tlfs[10]) == TEST_FAIL);
    }
    translation_fault_path = MSHV_TRANSLATE_HVCALL;
    translation_fault = MOCK_TRANSLATE_MISSING_AS_NOT_PRESENT;
    assert(execute(tlfs[11]) == TEST_FAIL);
    translation_fault = MOCK_TRANSLATE_WRONG_FAULT_GPA;
    assert(execute(tlfs[11]) == TEST_FAIL);
    translation_fault = MOCK_TRANSLATE_CORRECT;
    child_nx = 0;
    assert(execute(tlfs[8]) == TEST_SKIP);
    child_nx = 1;
    child_cpuid_extended_max = MSHV_X86_CPUID_EXTENDED_MAX;
    assert(execute(tlfs[8]) == TEST_SKIP);
    child_cpuid_extended_max = MSHV_X86_CPUID_EXTENDED_FEATURES;
    assert(execute(tlfs[8]) == TEST_PASS);
    const uint32_t segment_names[] = {MSHV_ES, MSHV_CS, MSHV_SS, MSHV_DS, MSHV_FS, MSHV_GS};
    const uint32_t table_names[] = {MSHV_IDTR, MSHV_GDTR};
    for (enum mock_register_path path = MOCK_REGISTER_HVCALL; path <= MOCK_REGISTER_IOCTL; ++path) {
        register_fault_path = path;
        for (unsigned i = 0; i < sizeof(segment_names) / sizeof(segment_names[0]); ++i) {
            register_fault_name = segment_names[i];
            for (unsigned field = 1; field <= 5; ++field) {
                register_corruption = field;
                assert(execute(tlfs[12]) == TEST_FAIL);
            }
            if (segment_names[i] == MSHV_FS || segment_names[i] == MSHV_GS) {
                register_corruption = 6;
                assert(execute(tlfs[12]) == TEST_FAIL);
            }
        }
        for (unsigned i = 0; i < sizeof(table_names) / sizeof(table_names[0]); ++i) {
            register_fault_name = table_names[i];
            for (unsigned field = 1; field <= 2; ++field) {
                register_corruption = field;
                assert(execute(tlfs[13]) == TEST_FAIL);
            }
            register_corruption = 5;
            assert(execute(tlfs[13]) == TEST_FAIL);
            register_corruption = 6;
            assert(execute(tlfs[13]) == TEST_FAIL);
        }
    }
    register_corruption = 0;
    alias_segments = 1;
    assert(execute(tlfs[12]) == TEST_FAIL);
    alias_segments = 0;
    alias_tables = 1;
    assert(execute(tlfs[13]) == TEST_FAIL);
    alias_tables = 0;
    poison_reserved_readback = 1;
    assert(execute(tlfs[12]) == TEST_PASS);
    assert(execute(tlfs[13]) == TEST_PASS);
    assert(execute(tlfs[14]) == TEST_PASS);
    assert(execute(tlfs[15]) == TEST_PASS);
    poison_reserved_readback = 0;
    accept_segment_reserved = 1;
    assert(execute(tlfs[14]) == TEST_FAIL);
    accept_segment_reserved = 0;
    accept_segment_limit = 1;
    assert(execute(tlfs[15]) == TEST_FAIL);
    accept_segment_limit = 0;
    for (int fault = MOCK_RUN_NO_MARKER; fault <= MOCK_RUN_CONTROL_INVALID; ++fault) {
        run_fault = fault;
        assert(execute(tlfs[19]) == TEST_FAIL);
        assert(invalid_run_calls == 0);
    }
    accept_segment_limit = 1;
    for (int fault = MOCK_RUN_CORRECT; fault <= MOCK_RUN_INVALID_WRITES_MARKER; ++fault) {
        run_fault = fault;
        assert(execute(tlfs[19]) == TEST_FAIL);
        assert(invalid_run_calls == (fault == MOCK_RUN_CORRECT || fault >= MOCK_RUN_ENTRY_ERRNO));
    }
    accept_segment_limit = 0;
    run_fault = MOCK_RUN_CORRECT;
    assert(execute(tlfs[19]) == TEST_PASS);
    corrupt_rejected_segment = 1;
    assert(execute(tlfs[14]) == TEST_FAIL);
    assert(execute(tlfs[15]) == TEST_FAIL);
    corrupt_rejected_segment = 0;
    for (int mode = 1; mode <= 2; ++mode) {
        accept_unknown_register = mode;
        assert(execute(tlfs[16]) == TEST_FAIL);
    }
    accept_unknown_register = 0;
    wrong_register_status = 1;
    assert(execute(tlfs[16]) == TEST_FAIL);
    wrong_register_status = 0;
    corrupt_rejected_name = 1;
    assert(execute(tlfs[16]) == TEST_FAIL);
    corrupt_rejected_name = 0;
    for (unsigned bit = 0; bit < 4; ++bit) {
        corrupt_identity = 1U << bit;
        assert(execute(tlfs[17]) == TEST_FAIL);
    }
    corrupt_identity = 0;
    nonzero_guest_os_id = 1;
    assert(execute(tlfs[17]) == TEST_FAIL);
    nonzero_guest_os_id = 0;
    for (unsigned i = 12; i < TLFS_CASE_COUNT; ++i)
        assert(execute(tlfs[i]) == TEST_PASS);
    puts("mshv TLFS mock checks passed");
    struct mshv_fixture f = {.device = -1, .partition = -1, .vp = -1};
    assert(mshv_roundtrip(&f, 0, 0) == TEST_FAIL);
    assert(mshv_roundtrip(&f, 5, 0) == TEST_FAIL);
    assert(mshv_check_gprs(&f, 0, 0) == TEST_FAIL);
    assert(mshv_check_gprs(&f, 5, 0) == TEST_FAIL);
    puts("mshv mock checks passed");
    return 0;
}
