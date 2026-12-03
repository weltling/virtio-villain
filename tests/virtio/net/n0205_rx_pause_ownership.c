/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0205: reclaimed RX buffers stay owned by the driver across pause.
 * Spec 2.7.14 returns buffer ownership when a used entry is observed.
 */
#include "virtio/net_lifecycle_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 2)
        TSKIP("RX ownership requires two descriptors");
    VV_TRY(vv_host_sync_wait(sync, "vv-net-rx-start", NULL, NULL));
    uint8_t *old_buffer = rig_alloc_pages(1);
    uint8_t *new_buffer = rig_alloc_pages(1);
    net_lifecycle_rx_post(dev, vr, 0, old_buffer);
    puts("vv-net-rx-first-ready");
    fflush(stdout);
    VV_TRY(net_lifecycle_receive(vr, 0, 0, old_buffer, 1));
    memset(old_buffer, 0xa5, PAGE_SIZE);
    __sync_synchronize();
    puts("vv-net-rx-pause-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-net-rx-pause-done", NULL, NULL));
    VV_TRY(net_lifecycle_reclaimed(old_buffer));
    if (vr->used->idx != 1)
        TFAIL("idle RX index changed after pause to %u", vr->used->idx);

    net_lifecycle_rx_post(dev, vr, 1, new_buffer);
    puts("vv-net-rx-second-ready");
    fflush(stdout);
    test_result_t result = net_lifecycle_receive(vr, 1, 1, new_buffer, 2);
    if (net_lifecycle_reclaimed(old_buffer) != TEST_PASS)
        return TEST_FAIL;
    return result;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, vr, &sync);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_TEST_Q_REQUIRES(N0205, VIRTIO_PCI_DEVICE_NET, test,
                         "RX ownership survives host pause and resume",
                         VIRTIO_SPEC_V1_2, "2.7.14", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
