/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_MMIO_H
#define RIG_MMIO_H

#include <stddef.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

struct rig_phys_mapping {
    void *mapping;
    size_t length;
    volatile void *base;
};

/* The descriptor can also refer to a resource file for host checks. */
static inline int rig_phys_map_fd(struct rig_phys_mapping *region, int fd,
                                  uint64_t address, size_t size)
{
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0 || !size) {
        errno = EINVAL;
        return -1;
    }
    size_t offset = address % (uint64_t)page_size;
    uint64_t aligned = address - offset;
    if (size > SIZE_MAX - offset || (off_t)aligned < 0 ||
        (uint64_t)(off_t)aligned != aligned) {
        errno = EOVERFLOW;
        return -1;
    }
    size_t length = size + offset;
    void *mapping = mmap(NULL, length, PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, (off_t)aligned);
    if (mapping == MAP_FAILED)
        return -1;
    region->mapping = mapping;
    region->length = length;
    region->base = (volatile uint8_t *)mapping + offset;
    return 0;
}

static inline int rig_phys_map(struct rig_phys_mapping *region,
                               uint64_t address, size_t size)
{
    int fd = open("/dev/mem", O_RDWR | O_SYNC);
    if (fd < 0)
        return -1;
    int result = rig_phys_map_fd(region, fd, address, size);
    int saved_errno = errno;
    close(fd);
    errno = saved_errno;
    return result;
}

static inline int rig_phys_unmap(struct rig_phys_mapping *region)
{
    if (munmap(region->mapping, region->length) < 0)
        return -1;
    region->mapping = NULL;
    region->base = NULL;
    region->length = 0;
    return 0;
}

/*
 * Raw native endian accesses with compiler barriers, not hardware barriers.
 * The caller supplies an address aligned for the requested width.
 * ARM64 uses plain loads and stores without address writeback so KVM gets
 * valid syndrome information for MMIO emulation.
 */
static inline uint8_t rig_mmio_read8(const volatile void *addr)
{
#if defined(__aarch64__)
    uint32_t value;
    __asm__ volatile("ldrb %w0, [%1]"
                     : "=r"(value) : "r"(addr) : "memory");
    return (uint8_t)value;
#else
    __asm__ volatile("" ::: "memory");
    uint8_t value = *(const volatile uint8_t *)addr;
    __asm__ volatile("" ::: "memory");
    return value;
#endif
}

static inline uint16_t rig_mmio_read16(const volatile void *addr)
{
#if defined(__aarch64__)
    uint32_t value;
    __asm__ volatile("ldrh %w0, [%1]"
                     : "=r"(value) : "r"(addr) : "memory");
    return (uint16_t)value;
#else
    __asm__ volatile("" ::: "memory");
    uint16_t value = *(const volatile uint16_t *)addr;
    __asm__ volatile("" ::: "memory");
    return value;
#endif
}

static inline uint32_t rig_mmio_read32(const volatile void *addr)
{
#if defined(__aarch64__)
    uint32_t value;
    __asm__ volatile("ldr %w0, [%1]"
                     : "=r"(value) : "r"(addr) : "memory");
    return value;
#else
    __asm__ volatile("" ::: "memory");
    uint32_t value = *(const volatile uint32_t *)addr;
    __asm__ volatile("" ::: "memory");
    return value;
#endif
}

static inline void rig_mmio_write8(volatile void *addr, uint8_t value)
{
#if defined(__aarch64__)
    __asm__ volatile("strb %w0, [%1]"
                     : : "r"((uint32_t)value), "r"(addr) : "memory");
#else
    __asm__ volatile("" ::: "memory");
    *(volatile uint8_t *)addr = value;
    __asm__ volatile("" ::: "memory");
#endif
}

static inline void rig_mmio_write16(volatile void *addr, uint16_t value)
{
#if defined(__aarch64__)
    __asm__ volatile("strh %w0, [%1]"
                     : : "r"((uint32_t)value), "r"(addr) : "memory");
#else
    __asm__ volatile("" ::: "memory");
    *(volatile uint16_t *)addr = value;
    __asm__ volatile("" ::: "memory");
#endif
}

static inline void rig_mmio_write32(volatile void *addr, uint32_t value)
{
#if defined(__aarch64__)
    __asm__ volatile("str %w0, [%1]"
                     : : "r"(value), "r"(addr) : "memory");
#else
    __asm__ volatile("" ::: "memory");
    *(volatile uint32_t *)addr = value;
    __asm__ volatile("" ::: "memory");
#endif
}

/* Read exactly len bytes without widening device accesses. */
static inline void rig_mmio_read_bytes(void *dst, const volatile void *src,
                                      size_t len)
{
    uint8_t *out = dst;
    const volatile uint8_t *in = src;
    for (size_t i = 0; i < len; i++)
        out[i] = rig_mmio_read8(in + i);
}

#endif /* RIG_MMIO_H */
