/* SPDX-License-Identifier: Apache-2.0 */
#include <assert.h>
#include <errno.h>

#include "virtio/blk_reset_helpers.h"
#include "../../tests/virtio/net/n0108_mq_config_queue_reset.c"

int vv_wait_scale = 1;
static struct virtio_pci_common_cfg cfg;
static struct vring *control;
static const char *scenario;
static unsigned waits;
static unsigned kicks;

static void check_packed_init(void)
{
    struct virtio_dev dev = {.common = &cfg};
    cfg.device_status = 0;
    cfg.device_feature = !strcmp(scenario, "packed-supported") ?
                         (1u << (VIRTIO_F_VERSION_1 - 32)) |
                         (1u << (VIRTIO_F_RING_PACKED - 32)) : 0;
    int result = virtio_pci_init_packed(&dev);
    if (!strcmp(scenario, "packed-supported")) {
        assert(result == 0);
        assert(cfg.device_status ==
               (VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER |
                VIRTIO_STATUS_FEATURES_OK));
        assert(cfg.driver_feature & (1u << (VIRTIO_F_RING_PACKED - 32)));
    } else {
        assert(result == -ENOTSUP);
        assert(cfg.device_status ==
               (VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER));
        assert(cfg.driver_feature == 0 && cfg.queue_enable == 0);
    }
}

ssize_t __wrap_pread(int fd, void *buffer, size_t count, off_t offset)
{
    (void)fd;
    assert(count == sizeof(uint64_t));
    *(uint64_t *)buffer = (1ULL << 63) | ((uint64_t)offset / 8);
    return sizeof(uint64_t);
}

int __wrap_usleep(useconds_t interval)
{
    (void)interval;
    waits++;
    cfg.queue_enable = 0;
    if (waits >= 2 && strcmp(scenario, "timeout") &&
        strcmp(scenario, "mq-reset-failure"))
        cfg.queue_reset = 0;
    return 0;
}

void __wrap_virtio_pci_kick(struct virtio_dev *dev, uint16_t queue)
{
    (void)dev;
    assert(queue == 4);
    kicks++;
    struct virtio_net_ctrl_hdr *header = (void *)(uintptr_t)control->desc[0].addr;
    struct virtio_net_ctrl_mq_pairs *pairs = (void *)(uintptr_t)control->desc[1].addr;
    uint8_t *status = (void *)(uintptr_t)control->desc[2].addr;
    assert(header->class == VIRTIO_NET_CTRL_MQ);
    assert(header->command == VIRTIO_NET_CTRL_MQ_VQ_PAIRS_SET);
    assert(pairs->virtqueue_pairs == 1);
    if (strcmp(scenario, "mq-missing-ack"))
        *status = !strcmp(scenario, "mq-error-ack") ? VIRTIO_NET_ERR : VIRTIO_NET_OK;
    control->used->ring[0].id = 0;
    control->used->ring[0].len = !strcmp(scenario, "mq-bad-length") ? 2 : 1;
    control->used->idx = 1;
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
    if (!strncmp(scenario, "packed-", 7)) {
        check_packed_init();
        return 0;
    }
    cfg.queue_enable = 1;
    cfg.queue_size = 4;
    cfg.num_queues = 5;
    cfg.device_feature = (1u << (VIRTIO_F_RING_RESET % 32)) |
                         (1u << VIRTIO_NET_F_MQ) | (1u << VIRTIO_NET_F_CTRL_VQ);
    struct virtio_dev dev = {.common = &cfg, .common_length = sizeof(cfg)};
    if (!strcmp(scenario, "canaries")) {
        check_canaries();
    } else if (!strncmp(scenario, "mq-", 3)) {
        struct virtio_net_config net = {.max_virtqueue_pairs = 2};
        dev.device_cfg = &net;
        dev.device_cfg_length = sizeof(net);
        struct vring ring;
        vring_alloc(&ring, 4);
        ring.queue = 4;
        control = &ring;
        test_result_t result = test_net_mq_during_reset(&dev, &ring);
        assert(result == (!strcmp(scenario, "mq-good") ? TEST_PASS : TEST_FAIL));
        assert(kicks == (!strcmp(scenario, "mq-reset-failure") ? 0u : 1u));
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
