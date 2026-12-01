/* SPDX-License-Identifier: Apache-2.0 */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "rig/clock.h"
#include "rig/io.h"
#include "rig/mmio.h"
#include "rig/pci.h"
#include "rig/perf.h"

static test_result_t check_fd(int fd, int flags, const char *operation, ...)
{
    va_list args;
    va_start(args, operation);
    test_result_t result = rig_check_fdv("ex", fd, flags, operation, args);
    va_end(args);
    return result;
}

static void check_io(void)
{
    int pipefd[2];
    assert(pipe2(pipefd, O_CLOEXEC) == 0);
    assert(check_fd(pipefd[0], FD_CLOEXEC, "pipe %u", 0u) == TEST_PASS);
    assert(fcntl(pipefd[0], F_SETFD, 0) == 0);
    assert(check_fd(pipefd[0], 0, "pipe") == TEST_PASS);
    assert(check_fd(pipefd[0], FD_CLOEXEC, "missing flag") == TEST_FAIL);
    int available = -1;
    assert(rig_expect_ioctl("ex", pipefd[0], FIONREAD, &available,
                             "pipe bytes", 0) == TEST_PASS);
    assert(available == 0);
    assert(rig_expect_ioctl("ex", -1, FIONREAD, &available,
                             "invalid fd", EBADF) == TEST_PASS);
    assert(rig_expect_ioctl("ex", -1, FIONREAD, &available,
                             "wrong expected errno", EINVAL) == TEST_FAIL);
    int closed = pipefd[0];
    assert(rig_close("ex", &pipefd[0], "pipe reader") == TEST_PASS);
    assert(pipefd[0] == -1);
    assert(rig_close("ex", &pipefd[0], "already released") == TEST_PASS);
    assert(rig_close("ex", &closed, "stale fd") == TEST_FAIL && closed == -1);
    assert(rig_close("ex", &pipefd[1], "pipe writer") == TEST_PASS);
}

static void check_pci_and_mapping(void)
{
    int fd = memfd_create("rig-guest-check", MFD_CLOEXEC);
    assert(fd >= 0);
    long page = sysconf(_SC_PAGESIZE);
    assert(page > 0 && ftruncate(fd, 3 * page) == 0);
    char error[256];
    uint16_t control = 0x8001, actual = 0;
    assert(pci_cfg_write_checked(fd, 0x42, &control, sizeof(control),
                                  error, sizeof(error)) == 0);
    assert(pci_msix_function_mask(fd, 0x40, 1, error, sizeof(error)) == 0);
    assert(pci_cfg_read_checked(fd, 0x42, &actual, sizeof(actual),
                                 error, sizeof(error)) == 0);
    assert(actual == 0xc001);
    assert(pci_msix_function_mask(fd, 0x40, 0, error, sizeof(error)) == 0);
    assert(pci_cfg_read_checked(fd, 0x42, &actual, sizeof(actual),
                                 error, sizeof(error)) == 0);
    assert(actual == control);
    control = 0;
    assert(pci_cfg_write_checked(fd, 0x42, &control, sizeof(control),
                                  error, sizeof(error)) == 0);
    assert(pci_msix_function_mask(fd, 0x40, 0, error, sizeof(error)) == -1);
    assert(strstr(error, "and Enable"));
    assert(pci_cfg_read_checked(fd, 3 * page - 1, &actual, sizeof(actual),
                                 error, sizeof(error)) == -1);
    assert(strstr(error, "short read"));
    assert(pci_cfg_write_checked(-1, 0, &control, sizeof(control),
                                  error, sizeof(error)) == -1);
    assert(strstr(error, "configuration write"));

    uint16_t status = 0x10;
    uint8_t pointer = 0x40;
    uint8_t capabilities[] = {PCI_CAP_ID_VNDR, 0x48, 0, 0, 0, 0, 0, 0,
                               PCI_CAP_ID_VNDR, 0};
    assert(pwrite(fd, &status, sizeof(status), PCI_STATUS) == sizeof(status));
    assert(pwrite(fd, &pointer, 1, PCI_CAP_PTR) == 1);
    assert(pwrite(fd, capabilities, sizeof(capabilities), 0x40) == sizeof(capabilities));
    struct pci_cap_iterator iterator = {0};
    uint8_t id;
    assert(pci_cap_next(fd, &iterator, &id, error, sizeof(error)) == 0x40);
    assert(id == PCI_CAP_ID_VNDR);
    assert(pci_cap_next(fd, &iterator, &id, error, sizeof(error)) == 0x48);
    assert(id == PCI_CAP_ID_VNDR);
    assert(pci_cap_next(fd, &iterator, &id, error, sizeof(error)) == 0);
    pointer = 0x40;
    assert(pwrite(fd, &pointer, 1, 0x49) == 1);
    iterator = (struct pci_cap_iterator){0};
    assert(pci_cap_next(fd, &iterator, &id, error, sizeof(error)) == 0x40);
    assert(pci_cap_next(fd, &iterator, &id, error, sizeof(error)) == 0x48);
    assert(pci_cap_next(fd, &iterator, &id, error, sizeof(error)) == -1);
    assert(strstr(error, "cyclic"));
    pointer = 0x20;
    assert(pwrite(fd, &pointer, 1, PCI_CAP_PTR) == 1);
    iterator = (struct pci_cap_iterator){0};
    assert(pci_cap_next(fd, &iterator, &id, error, sizeof(error)) == -1);
    assert(ftruncate(fd, 0x41) == 0);
    pointer = 0x40;
    assert(pwrite(fd, &pointer, 1, PCI_CAP_PTR) == 1);
    iterator = (struct pci_cap_iterator){0};
    assert(pci_cap_next(fd, &iterator, &id, error, sizeof(error)) == -1);
    assert(strstr(error, "short read"));
    assert(ftruncate(fd, 3 * page) == 0);

    struct rig_phys_mapping region = {0};
    assert(rig_phys_map_fd(&region, fd, page + 13, page) == 0);
    assert(region.length == (size_t)page + 13);
    assert((volatile uint8_t *)region.base ==
           (volatile uint8_t *)region.mapping + 13);
    rig_mmio_write8(region.base, 0xa5);
    rig_mmio_write8((volatile uint8_t *)region.base + page - 1, 0x5a);
    uint8_t byte = 0;
    assert(pread(fd, &byte, 1, page + 13) == 1 && byte == 0xa5);
    assert(pread(fd, &byte, 1, 2 * page + 12) == 1 && byte == 0x5a);
    assert(rig_phys_unmap(&region) == 0);
    assert(!region.mapping && !region.base && !region.length);
    assert(rig_phys_map_fd(&region, fd, 1, SIZE_MAX) == -1 && errno == EOVERFLOW);
    assert(rig_phys_map_fd(&region, fd, 0, 0) == -1 && errno == EINVAL);
    assert(rig_phys_map_fd(&region, -1, 0, page) == -1);
    assert(close(fd) == 0);

    uint32_t table[12] = {0};
    table[7] = 0xa0;
    assert(pci_msix_vector_mask((volatile uint8_t *)table, 1, 1) == 0);
    assert(table[7] == 0xa1 && table[3] == 0 && table[11] == 0);
    assert(pci_msix_vector_mask((volatile uint8_t *)table, 1, 0) == 0);
    assert(table[7] == 0xa0);
    uint32_t pba[] = {0x80000001u, 0x12345678u};
    assert(pci_msix_pending32((const volatile uint8_t *)pba, 1) == 0x12345678u);
}

static void check_perf_and_catalog(void)
{
    uint64_t samples[1];
    struct rig_latency latency = {
        .tsc_hz = 2000000000, .samples = samples, .sample_capacity = 1,
    };
    struct rig_latency_slot slot = {.start = 100, .cpu = 3, .selected = true};
    assert(rig_latency_record(&latency, &slot, 120, 4) == -1);
    assert(rig_latency_record(&latency, &slot, 99, 3) == -1);
    assert(latency.sample_count == 0 && slot.selected);
    assert(rig_latency_record(&latency, &slot, 120, 3) == 0);
    assert(latency.sample_count == 1 && samples[0] == 10 && !slot.selected);
    assert(rig_latency_record(&latency, &slot, 140, 3) == 0);
    slot.selected = true;
    assert(rig_latency_record(&latency, &slot, 140, 3) == -1);

    struct perf_request_slot slots[2];
    for (unsigned i = 0; i < 2; i++) {
        perf_slot_init(&slots[i], i, 7 + i, NULL);
        assert(perf_slot_prepare(&slots[i]) == 0);
        assert(perf_slot_submit(&slots[i]) == 0);
    }
    assert(perf_slots_complete(slots, 2, 8) == 1);
    assert(perf_slots_complete(slots, 2, 8) == -1);
    assert(perf_slots_complete(slots, 2, 9) == -1);
    assert(slots[0].state == PERF_SLOT_SUBMITTED);
    assert(perf_slots_complete(slots, 2, 7) == 0);
    assert(perf_slot_prepare(&slots[1]) == 0);
    struct perf_run_stats stats;
    perf_stats_init(&stats);
    perf_stats_submit(&stats, 2, true);
    perf_stats_complete(&stats);
    perf_stats_submit(&stats, 1, false);
    assert(stats.submissions == 3 && stats.completions == 1 &&
           stats.notifications == 1);

    struct timespec start = {.tv_sec = 2, .tv_nsec = 900000000};
    struct timespec end = {.tv_sec = 3, .tv_nsec = 100000000};
    assert(rig_elapsed_ns(&start, &end) == 200000000);
    char *catalog = NULL;
    size_t size = 0;
    FILE *stream = open_memstream(&catalog, &size);
    assert(stream);
    rig_catalog_write(stream, "A1", "description", "1.2", "3");
    fputc('\n', stream);
    rig_catalog_write(stream, "A2", "other", NULL, NULL);
    fputc('\n', stream);
    rig_catalog_pretty_write(stream, "A3", "long description", "1.2", "4", 4, 5);
    rig_catalog_pretty_write(stream, "A4", "short", "1.2", "5", 4, 5);
    assert(fclose(stream) == 0);
    assert(!strcmp(catalog, "A1\tdescription\t1.2\t3\nA2\tother\t\t\n"
                   "A3   long~ 1.2 4\nA4   short 1.2 5\n"));
    free(catalog);
}

int main(void)
{
    check_io();
    check_pci_and_mapping();
    check_perf_and_catalog();
    puts("guest core host checks passed");
    return 0;
}
