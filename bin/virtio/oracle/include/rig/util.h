/* SPDX-License-Identifier: Apache-2.0 */
#ifndef RIG_UTIL_H
#define RIG_UTIL_H

/*
 * Userspace guest-RAM override of include/rig/util.h for the Virtio
 * oracle runner. Replaces the guest initramfs /proc/self/pagemap,
 * /proc/iomem and MAP_LOCKED helpers with declarations backed by the
 * runner's synthetic guest RAM arena.
 */
#ifndef RIG_TAG
#error "Define RIG_TAG before including rig/util.h"
#endif

#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define PAGE_SIZE 4096

#define rig_log(fmt, ...) \
    fprintf(stderr, "[" RIG_TAG "] " fmt "\n", ##__VA_ARGS__)

#define rig_die(fmt, ...) do { \
    fprintf(stderr, "[" RIG_TAG "] FATAL: " fmt "\n", ##__VA_ARGS__); \
    exit(1); \
} while (0)

void    *rig_alloc_pages(size_t n);
uint64_t rig_virt_to_phys(void *vaddr);
uint64_t rig_parse_ram_top(void);
int      rig_find_ram_range(uint64_t len, uint64_t *base);
void    *rig_alloc_page_near_ram_top(uint64_t ram_top, uint64_t *phys_out);
void    *rig_alloc_page_high(uint64_t *phys_out);

#endif /* RIG_UTIL_H */
