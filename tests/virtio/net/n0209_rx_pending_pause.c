/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0209: an RX buffer offered before pause completes after resume.
 * Spec 2.7.6 makes buffers available until the device uses them.
 */
#include "virtio/net_lifecycle_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 2)
        TSKIP("pending RX requires two descriptors");
    VV_TRY(vv_host_sync_wait(sync, "vv-net-rx-pending-start", NULL, NULL));
    uint8_t *old_buffer = rig_alloc_pages(1);
    uint8_t *buffer = rig_alloc_pages(1);
    net_lifecycle_rx_post(dev, vr, 0, old_buffer);
    puts("vv-net-rx-pending-first-ready");
    fflush(stdout);
    VV_TRY(net_lifecycle_receive(vr, 0, 0, old_buffer, 1));
    memset(old_buffer, 0xa5, PAGE_SIZE);
    net_lifecycle_rx_post(dev, vr, 1, buffer);
    puts("vv-net-rx-pending-pause-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-net-rx-pending-resumed", NULL, NULL));
    VV_TRY(net_lifecycle_reclaimed(old_buffer));
    if (vr->used->idx != 1)
        TFAIL("pending RX completed before packet injection");

    puts("vv-net-rx-pending-inject-ready");
    fflush(stdout);
    VV_TRY(net_lifecycle_receive(vr, 1, 1, buffer, 2));
    VV_TRY(net_lifecycle_reclaimed(old_buffer));
    if (vr->used->idx != 2 || vr->avail->idx != 2)
        TFAIL("pending RX did not complete exactly once without reposting");
    return TEST_PASS;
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

REGISTER_TEST_Q_REQUIRES(N0209, VIRTIO_PCI_DEVICE_NET, test,
                         "pending RX survives pause without reposting",
                         VIRTIO_SPEC_V1_2, "2.7.6", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
