/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0207: reclaimed RX buffers stay owned by the driver across restoration.
 * Spec 2.7.14 returns buffer ownership when a used entry is observed.
 */
#include "virtio/net_lifecycle_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 2)
        TSKIP("RX ownership requires two descriptors");
    VV_TRY(vv_host_sync_wait(sync, "vv-net-rx-restore-start", NULL, NULL));
    uint8_t *old_buffer = rig_alloc_pages(1);
    uint8_t *new_buffer = rig_alloc_pages(1);
    net_lifecycle_rx_post(dev, vr, 0, old_buffer);
    puts("vv-net-rx-restore-first-ready");
    fflush(stdout);
    VV_TRY(net_lifecycle_receive(vr, 0, 0, old_buffer, 1));
    memset(old_buffer, 0xa5, PAGE_SIZE);
    __sync_synchronize();

    puts("vv-net-rx-restore-ready");
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, "vv-net-rx-saved", "vv-net-rx-restored",
                            &matched));
    if (matched == 0) {
        net_lifecycle_rx_post(dev, vr, 1, new_buffer);
        puts("vv-net-rx-restore-mutated");
        fflush(stdout);
        VV_TRY(vv_host_sync_wait(sync, "vv-net-rx-restored", NULL, NULL));
        TFAIL("snapshot load did not restore guest execution state");
    }
    VV_TRY(net_lifecycle_reclaimed(old_buffer));
    if (vr->used->idx != 1 || vr->avail->idx != 1)
        TFAIL("RX queue progress was not restored to one completion");
    net_lifecycle_rx_post(dev, vr, 1, new_buffer);
    puts("vv-net-rx-restore-second-ready");
    fflush(stdout);
    VV_TRY(net_lifecycle_receive(vr, 1, 1, new_buffer, 2));
    VV_TRY(net_lifecycle_reclaimed(old_buffer));
    if (vr->used->idx != 2 || vr->used->ring[0].id != 0)
        TFAIL("RX replay after restoration");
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

REGISTER_TEST_Q_REQUIRES(N0207, VIRTIO_PCI_DEVICE_NET, test,
                         "RX ownership survives actual state restoration",
                         VIRTIO_SPEC_V1_2, "2.7.14", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
