/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0032: blk_concurrent_multiqueue
 *
 * Submit read requests simultaneously on two different queues and wait
 * for both to complete. Tests that the VMM handles concurrent I/O
 * across multiple queues without corruption or deadlock.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_concurrent_mq(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    if (cfg->num_queues < 2)
        return TEST_SKIP;

    /*
     * Reset and reinitialize with two queues under our control.
     */
    virtio_pci_reset(dev);

    cfg->device_status = VIRTIO_STATUS_ACKNOWLEDGE;
    __sync_synchronize();
    cfg->device_status |= VIRTIO_STATUS_DRIVER;
    __sync_synchronize();

    cfg->device_feature_select = 0;
    __sync_synchronize();
    cfg->driver_feature_select = 0;
    cfg->driver_feature = cfg->device_feature;
    cfg->driver_feature_select = 1;
    cfg->driver_feature = virtio_pci_base_features_hi(dev);
    cfg->device_status |= VIRTIO_STATUS_FEATURES_OK;
    __sync_synchronize();

    if (!(cfg->device_status & VIRTIO_STATUS_FEATURES_OK))
        return TEST_SKIP;

    struct vring q0, q1;
    vring_alloc(&q0, 64);
    vring_alloc(&q1, 64);
    vring_attach(dev, &q0, 0);
    vring_attach(dev, &q1, 1);

    cfg->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();

    /* Prepare request on queue 0: read sector 0 */
    struct virtio_blk_outhdr *hdr0 = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data0 = rig_alloc_pages(1);
    uint8_t *status0 = rig_alloc_pages(1);

    *status0 = 0xFF;

    vv_desc(&q0, 0, hdr0, sizeof(*hdr0), VRING_DESC_F_NEXT, 1);
    vv_desc(&q0, 1, data0, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(&q0, 2, status0, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(&q0, 0, 0);
    vring_raw_set_avail_idx(&q0, 1);

    /* Prepare request on queue 1: read sector 1 */
    struct virtio_blk_outhdr *hdr1 = blk_hdr(VIRTIO_BLK_T_IN, 1);
    uint8_t *data1 = rig_alloc_pages(1);
    uint8_t *status1 = rig_alloc_pages(1);

    *status1 = 0xFF;

    vv_desc(&q1, 0, hdr1, sizeof(*hdr1), VRING_DESC_F_NEXT, 1);
    vv_desc(&q1, 1, data1, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(&q1, 2, status1, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(&q1, 0, 0);
    vring_raw_set_avail_idx(&q1, 1);

    /* Kick both queues simultaneously */
    __sync_synchronize();
    virtio_pci_kick(dev, 0);
    virtio_pci_kick(dev, 1);

    /* Wait for both to complete */
    int elapsed = 0;
    int step = 10000;
    int done0 = 0, done1 = 0;
    while (elapsed < 1000000) {
        usleep(step);
        __sync_synchronize();
        if (!done0 && q0.used->idx != 0)
            done0 = 1;
        if (!done1 && q1.used->idx != 0)
            done1 = 1;
        if (done0 && done1)
            return TEST_PASS;
        elapsed += step;
    }

    __sync_synchronize();
    uint8_t dev_status = cfg->device_status;
    if (dev_status == 0)
        TWEDGED("dev_status == 0");
    TREJECT("no device response within timeout");
}

REGISTER_TEST_DEV_REQUIRES(B0032, VIRTIO_PCI_DEVICE_BLK, test_blk_concurrent_mq,
                  "Concurrent requests on two queues",
                  VIRTIO_SPEC_V1_2, "5.2.6",
                  0, 2);
