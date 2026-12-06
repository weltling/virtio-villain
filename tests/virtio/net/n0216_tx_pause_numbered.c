/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0216: Numbered frames sent before, during and after a host pause
 * reach the host exactly once and in order. Frames offered just before
 * the pause may still be in flight. Spec 2.7.13 transmits each available
 * buffer once and 5.1.6.2 sends the frame unchanged.
 */
#include "virtio/net_tx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 10)
        TSKIP("TX pause requires ten descriptors");
    VV_TRY(net_tx_start(sync, "n0216"));
    uint16_t heads[3];
    uint16_t previous = vr->used->idx;
    net_tx_offer(dev, vr, 0, 1, 3, 60, heads);
    VV_TRY(net_tx_complete(vr, previous, heads, 3));

    previous = vr->used->idx;
    net_tx_offer(dev, vr, 6, 4, 2, 60, heads);
    puts("vv-n0216-pause-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-n0216-resumed", NULL, NULL));
    VV_TRY(net_tx_complete(vr, previous, heads, 2));

    previous = vr->used->idx;
    net_tx_offer(dev, vr, 0, 6, 3, 60, heads);
    VV_TRY(net_tx_complete(vr, previous, heads, 3));
    return net_tx_verify(sync, "n0216");
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0216, VIRTIO_PCI_DEVICE_NET, test,
                         "numbered TX across pause arrives once in order",
                         VIRTIO_SPEC_V1_2, "2.7.13", 1,
                         1ULL << VIRTIO_F_VERSION_1, 2);
