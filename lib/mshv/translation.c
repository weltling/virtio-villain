/* SPDX-License-Identifier: Apache-2.0 */
#include <errno.h>
#include <inttypes.h>
#include <string.h>
#include <sys/mman.h>

#include "mshv/mshv.h"

void mshv_reset_page_tables(struct mshv_paging_fixture *tables)
{
    memset(tables->memory, 0, tables->region.size);
    const size_t entries = MSHV_HV_PAGE_SIZE / sizeof(*tables->memory);
    tables->walk[0] = tables->memory;
    tables->walk[1] = tables->memory + entries;
    tables->walk[2] = tables->memory + 2 * entries + 1;
    tables->walk[3] = tables->memory + 3 * entries;
    for (unsigned level = 0; level < MSHV_GVA_LEVELS; ++level)
        *tables->walk[level] = (MSHV_GVA_GUEST_BASE + (level + 1) * MSHV_HV_PAGE_SIZE) |
                               MSHV_PTE_PRESENT | MSHV_PTE_WRITABLE;
    tables->walk[3][1] = (MSHV_GVA_GUEST_BASE + 5 * MSHV_HV_PAGE_SIZE) | MSHV_PTE_PRESENT;
}

test_result_t mshv_release_page_tables(struct mshv_fixture *f,
                                       struct mshv_paging_fixture *tables)
{
    test_result_t result = TEST_PASS;
    if (tables->mapped) {
        tables->region.flags = 1U << MSHV_SET_MEM_BIT_UNMAP;
        if (mshv_expect_ioctl(f->partition, MSHV_SET_GUEST_MEMORY, &tables->region,
                              "unmap guest page tables", 0) != TEST_PASS)
            result = TEST_FAIL;
        tables->mapped = 0;
    }
    if (tables->memory) {
        uint64_t *memory = tables->memory;
        tables->memory = NULL;
        if (munmap(memory, tables->region.size) != 0)
            TFAIL("release guest page tables: errno=%d (%s)", errno, strerror(errno));
    }
    return result;
}

test_result_t mshv_create_paging_fixture(struct mshv_fixture *f,
                                        struct mshv_paging_fixture *tables, uint8_t flags)
{
    *tables = (struct mshv_paging_fixture){0};
    if (mshv_create_configured(f, MSHV_PARTITION_FLAGS_NONE, MSHV_TLFS_BASIC_FEATURES) != TEST_PASS)
        return TEST_FAIL;
    const size_t size = MSHV_GVA_PAGES * MSHV_HV_PAGE_SIZE;
    uint64_t *memory = mmap(NULL, size, PROT_READ | PROT_WRITE,
                            MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED)
        TFAIL("allocate guest page tables: errno=%d (%s)", errno, strerror(errno));
    tables->memory = memory;
    tables->region = (struct mshv_user_mem_region){
        .size = size,
        .guest_pfn = MSHV_GVA_GUEST_BASE / MSHV_HV_PAGE_SIZE,
        .userspace_addr = (uintptr_t)memory,
        .flags = flags,
    };
    mshv_reset_page_tables(tables);
    if (mshv_expect_ioctl(f->partition, MSHV_SET_GUEST_MEMORY, &tables->region,
                          "map guest page tables", 0) != TEST_PASS)
        goto out;
    tables->mapped = 1;
    if (mshv_set_long_mode(f, MSHV_GVA_GUEST_BASE) != TEST_PASS)
        goto out;
    return TEST_PASS;
out:
    mshv_release_page_tables(f, tables);
    return TEST_FAIL;
}

test_result_t mshv_expect_translation(struct mshv_fixture *f, enum mshv_translation_path path,
                                      uint64_t gva, uint64_t flags,
                                      enum hv_translate_gva_result_code expected,
                                      uint64_t expected_gpa)
{
    int valid_gpa = expected == HV_TRANSLATE_GVA_SUCCESS || expected == HV_TRANSLATE_GVA_GPA_UNMAPPED;
    if (path == MSHV_TRANSLATE_HVCALL) {
        struct hv_input_translate_gva input = {
            .flags = flags,
            .gva_page = gva / MSHV_HV_PAGE_SIZE,
        };
        struct hv_output_translate_gva output;
        memset(&output, 0xa5, sizeof(output));
        struct mshv_root_hvcall hvcall = {
            .code = HVCALL_TRANSLATE_VIRTUAL_ADDRESS,
            .in_sz = sizeof(input),
            .out_sz = sizeof(output),
            .in_ptr = (uintptr_t)&input,
            .out_ptr = (uintptr_t)&output,
        };
        if (mshv_expect_hvcall(f->vp, &hvcall, "translate virtual page", MSHV_HVCALL_SUCCESS) != TEST_PASS)
            return TEST_FAIL;
        if ((uint32_t)output.result != (uint32_t)expected)
            TFAIL("hypercall translation GVA=0x%" PRIx64 " flags=0x%" PRIx64
                  ": expected result=%u, actual=%u",
                  gva, flags, (unsigned)expected, (unsigned)(uint32_t)output.result);
        if (valid_gpa && output.gpa_page != expected_gpa / MSHV_HV_PAGE_SIZE)
            TFAIL("hypercall translation GVA=0x%" PRIx64 ": expected GPA page=0x%" PRIx64
                  ", actual=0x%" PRIx64 " raw result=0x%" PRIx64,
                  gva, expected_gpa / MSHV_HV_PAGE_SIZE, output.gpa_page, output.result);
        return TEST_PASS;
    }
    if (path != MSHV_TRANSLATE_IOCTL)
        TFAIL("internal translation path: expected hypercall or ioctl, actual=%u", (unsigned)path);
    enum hv_translate_gva_result_code result = (enum hv_translate_gva_result_code)UINT32_MAX;
    uint64_t gpa = UINT64_MAX;
    struct mshv_translate_gva args = {.gva = gva, .flags = flags, .result = &result, .gpa = &gpa};
    if (mshv_expect_ioctl(f->vp, MSHV_TRANSLATE_GVA, &args, "translate virtual address", 0) != TEST_PASS)
        return TEST_FAIL;
    if (result != expected)
        TFAIL("translation GVA=0x%" PRIx64 " flags=0x%" PRIx64 ": expected result=%u, actual=%u",
              gva, flags, (unsigned)expected, (unsigned)result);
    if (valid_gpa && gpa != expected_gpa)
        TFAIL("translation GVA=0x%" PRIx64 ": expected GPA=0x%" PRIx64
              ", actual=0x%" PRIx64, gva, expected_gpa, gpa);
    return TEST_PASS;
}

test_result_t mshv_check_translation(struct mshv_fixture *f, uint64_t gva, uint64_t flags,
                                     enum hv_translate_gva_result_code expected,
                                     uint64_t expected_gpa)
{
    for (enum mshv_translation_path path = MSHV_TRANSLATE_HVCALL; path < MSHV_TRANSLATE_PATH_COUNT; ++path) {
        if (mshv_expect_translation(f, path, gva, flags, expected, expected_gpa) != TEST_PASS)
            return TEST_FAIL;
    }
    return TEST_PASS;
}
