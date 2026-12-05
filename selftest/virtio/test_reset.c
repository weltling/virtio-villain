/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>

#include "virtio/blk_reset_helpers.h"

int vv_wait_scale = 1;
static struct virtio_pci_common_cfg cfg;
static const char *scenario;
static unsigned waits;

int __wrap_usleep(useconds_t interval)
{
    (void)interval;
    waits++;
    cfg.queue_enable = 0;
    if (waits >= 2 && strcmp(scenario, "timeout"))
        cfg.queue_reset = 0;
    return 0;
}

static void check_canaries(void)
{
    struct vring ring = {.used = rig_alloc_pages(1)};
    struct vv_host_sync sync = {
        .ring = &ring, .data = rig_alloc_pages(1), .status = rig_alloc_pages(1),
    };
    uint8_t *buffers[] = {sync.data, sync.status, (uint8_t *)ring.used};
    blk_reset_poison(&sync);
    assert(blk_reset_check(&sync) == TEST_PASS);
    for (unsigned buffer = 0; buffer < 3; buffer++) {
        buffers[buffer][PAGE_SIZE - 1] ^= 1;
        assert(blk_reset_check(&sync) == TEST_FAIL);
        buffers[buffer][PAGE_SIZE - 1] ^= 1;
    }
    assert(blk_reset_check(&sync) == TEST_PASS);
}

int main(int argc, char **argv)
{
    assert(argc == 2);
    scenario = argv[1];
    cfg.queue_enable = 1;
    struct virtio_dev dev = {.common = &cfg, .common_length = sizeof(cfg)};
    if (!strcmp(scenario, "canaries")) {
        check_canaries();
    } else if (!strcmp(scenario, "absent")) {
        dev.common_length = offsetof(struct virtio_pci_common_cfg, queue_reset);
        cfg.queue_select = 7;
        assert(virtio_pci_queue_reset(&dev, 2) == -1);
        assert(cfg.queue_select == 7 && cfg.queue_reset == 0 && waits == 0);
    } else {
        int result = virtio_pci_queue_reset(&dev, 2);
        assert(cfg.queue_select == 2);
        if (!strcmp(scenario, "timeout")) {
            assert(result == -1 && waits == 1000 && cfg.queue_reset == 1);
        } else {
            assert(result == 0 && waits == 2 && cfg.queue_reset == 0);
        }
    }
    return 0;
}
