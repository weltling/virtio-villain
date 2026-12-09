/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_BLK_DATA_HELPERS_H
#define VV_BLK_DATA_HELPERS_H

#include "virtio/host_sync.h"

/* Host and guest agree on this data area. Sector 0 holds host tokens. */
#define BLK_DATA_SECTOR 64
#define BLK_DATA_SECTORS 16
#define BLK_DATA_BYTES (BLK_DATA_SECTORS * 512)
#define BLK_DATA_FIRST_SLOT 3

struct blk_segment {
    void *buffer;
    uint32_t length;
    uint16_t flags;
};

/*
 * Pattern shared with lib/python/virtio/blk_data.py. Each 32 bit
 * little endian word at disk byte offset o is (o * 2654435761) ^ seed.
 */
static inline void blk_data_pattern(uint8_t *buffer, uint64_t sector,
                                    size_t length, uint32_t seed)
{
    uint64_t base = sector * 512;
    for (size_t i = 0; i < length; i += 4) {
        uint32_t word = (uint32_t)((base + i) * 2654435761u) ^ seed;
        memcpy(buffer + i, &word, sizeof(word));
    }
}

/* FNV-1a 64, shared with the host side. */
static inline uint64_t blk_data_hash(const uint8_t *buffer, size_t length)
{
    uint64_t hash = 0xcbf29ce484222325ULL;
    for (size_t i = 0; i < length; i++) {
        hash ^= buffer[i];
        hash *= 0x100000001b3ULL;
    }
    return hash;
}

/*
 * Submit one request on the host sync ring after its reserved slots,
 * directly or through an indirect table, and return the status byte.
 */
static inline test_result_t blk_data_submit(struct vv_host_sync *sync,
                                            uint32_t type, uint64_t sector,
                                            const struct blk_segment *segments,
                                            unsigned count, int indirect,
                                            uint8_t *status)
{
    struct vring *ring = sync->ring;
    unsigned total = count + 2;
    if (BLK_DATA_FIRST_SLOT + (indirect ? 1 : total) > ring->size)
        TSKIP("block queue of size %u cannot hold %u descriptors",
              ring->size, total);
    struct virtio_blk_outhdr *header = blk_hdr(type, sector);
    uint8_t *state = rig_alloc_pages(1);
    *state = 0xff;
    struct vring_desc *table = indirect ? rig_alloc_pages(1) : NULL;
    for (unsigned i = 0; i < total; i++) {
        void *buffer;
        uint32_t length;
        uint16_t flags;
        if (i == 0) {
            buffer = header;
            length = sizeof(*header);
            flags = 0;
        } else if (i + 1 == total) {
            buffer = state;
            length = 1;
            flags = VRING_DESC_F_WRITE;
        } else {
            buffer = segments[i - 1].buffer;
            length = segments[i - 1].length;
            flags = segments[i - 1].flags;
        }
        if (i + 1 < total)
            flags |= VRING_DESC_F_NEXT;
        if (table) {
            table[i].addr = rig_virt_to_phys(buffer);
            table[i].len = length;
            table[i].flags = flags;
            table[i].next = i + 1;
        } else {
            vv_desc(ring, BLK_DATA_FIRST_SLOT + i, buffer, length, flags,
                    BLK_DATA_FIRST_SLOT + i + 1);
        }
    }
    if (table)
        vring_raw_set_desc(ring, BLK_DATA_FIRST_SLOT, rig_virt_to_phys(table),
                           total * sizeof(*table), VRING_DESC_F_INDIRECT, 0);
    uint16_t previous = ring->used->idx;
    __sync_synchronize();
    vring_submit(ring, BLK_DATA_FIRST_SLOT);
    if (sync->device)
        virtio_pci_kick(sync->device, ring->queue);
    else
        virtio_mmio_kick(sync->mmio_device, ring->queue);
    VV_TRY(vv_wait_used_one(ring, previous, BLK_DATA_FIRST_SLOT, NULL,
                            vv_host_timeout_ms()));
    sync->completed = ring->used->idx;
    __sync_synchronize();
    *status = *state;
    return TEST_PASS;
}

/* Split buffer into count equal writable or readable segments. */
static inline unsigned blk_data_split(struct blk_segment *segments,
                                      uint8_t *buffer, size_t length,
                                      unsigned count, uint16_t flags)
{
    for (unsigned i = 0; i < count; i++) {
        segments[i].buffer = buffer + i * (length / count);
        segments[i].length = length / count;
        segments[i].flags = flags;
    }
    return count;
}

/* Announce marker and wait for the host hash of the data area. */
static inline test_result_t blk_data_host_hash(struct vv_host_sync *sync,
                                               const char *marker,
                                               const char *prefix,
                                               uint64_t *hash)
{
    puts(marker);
    fflush(stdout);
    size_t length = strlen(prefix);
    struct timespec start, now;
    if (clock_gettime(CLOCK_MONOTONIC, &start) < 0)
        TFAIL("read host synchronization clock: %s", strerror(errno));
    for (;;) {
        VV_TRY(vv_host_sync_read(sync, 0));
        if (!memcmp(sync->data, prefix, length)) {
            char text[17];
            memcpy(text, sync->data + length, 16);
            text[16] = 0;
            char *end;
            *hash = strtoull(text, &end, 16);
            if (end != text + 16)
                TFAIL("malformed host hash token %.40s", sync->data);
            return TEST_PASS;
        }
        if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
            TFAIL("read host synchronization clock: %s", strerror(errno));
        if ((now.tv_sec - start.tv_sec) * 1000 >= 10 * vv_host_timeout_ms())
            TSKIP("host image hash unavailable");
        usleep(1000);
    }
}

#endif
