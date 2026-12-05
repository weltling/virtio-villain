/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_BLK_RESET_HELPERS_H
#define VV_BLK_RESET_HELPERS_H

#include "virtio/host_sync.h"

static inline void blk_reset_poison(struct vv_host_sync *sync)
{
    memset(sync->data, 0xa5, PAGE_SIZE);
    memset(sync->status, 0xa5, PAGE_SIZE);
    memset(sync->ring->used, 0xa5, PAGE_SIZE);
    __sync_synchronize();
}

static inline test_result_t blk_reset_check(const struct vv_host_sync *sync)
{
    const uint8_t *buffers[] = {
        sync->data, sync->status, (const uint8_t *)sync->ring->used,
    };
    const char *names[] = {"data", "status", "used ring"};
    __sync_synchronize();
    for (unsigned buffer = 0; buffer < 3; buffer++) {
        for (unsigned byte = 0; byte < PAGE_SIZE; byte++) {
            if (buffers[buffer][byte] != 0xa5)
                TFAIL("reset %s changed at byte %u", names[buffer], byte);
        }
    }
    return TEST_PASS;
}

static inline test_result_t blk_reset_observe(const struct vv_host_sync *sync)
{
    for (int elapsed = 0; elapsed < vv_host_timeout_ms() / 10; elapsed++) {
        VV_TRY(blk_reset_check(sync));
        usleep(1000);
    }
    return blk_reset_check(sync);
}

#endif
