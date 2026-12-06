/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0217: Frames sent before an actual state restoration are not sent
 * again afterwards, and frames sent after it reach the host once and in
 * order. Spec 2.7.13 transmits each available buffer once.
 */
#include "virtio/net_tx_helpers.h"

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 6)
        TSKIP("TX restore requires six descriptors");
    VV_TRY(net_tx_start(sync, "n0217"));
    uint16_t heads[3];
    uint16_t previous = vr->used->idx;
    net_tx_offer(dev, vr, 0, 1, 3, 60, heads);
    VV_TRY(net_tx_complete(vr, previous, heads, 3));
    puts("vv-n0217-restore-ready");
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, "vv-n0217-saved", "vv-n0217-restored",
                             &matched));
    if (matched == 0) {
        puts("vv-n0217-mutated");
        fflush(stdout);
        VV_TRY(vv_host_sync_wait(sync, "vv-n0217-restored", NULL, NULL));
        TFAIL("snapshot load did not restore guest execution state");
    }
    previous = vr->used->idx;
    net_tx_offer(dev, vr, 0, 4, 3, 60, heads);
    VV_TRY(net_tx_complete(vr, previous, heads, 3));
    return net_tx_verify(sync, "n0217");
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    return net_rx_with_sync(dev, vr, check);
}

REGISTER_TEST_Q_REQUIRES(N0217, VIRTIO_PCI_DEVICE_NET, test,
                         "numbered TX across restore arrives once in order",
                         VIRTIO_SPEC_V1_2, "2.7.13", 1,
                         1ULL << VIRTIO_F_VERSION_1, 2);
