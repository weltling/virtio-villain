/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0049: After VQ_PAIRS_SET enables a second pair, a frame sent on
 * transmitq2 reaches the host intact. Spec 5.1.6.5.5 enables further
 * queue pairs only through that command.
 */
#include "virtio/net_tx_helpers.h"

static struct vring *control;

static test_result_t check(struct virtio_dev *dev, struct vring *tx,
                           struct vv_host_sync *sync)
{
    VV_TRY(net_ctrl_pairs(dev, control, 2));
    return net_tx_frames(dev, tx, sync, "n0049", 1, 1, 60);
}

static test_result_t test(struct virtio_dev *dev, struct vring *tx,
                          struct vring *ctrl)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_MQ) ||
        !virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ))
        TSKIP("MQ control is unavailable");
    if (!dev->device_cfg || dev->device_cfg_length < 10 ||
        rig_mmio_read16((const volatile uint8_t *)dev->device_cfg + 8) < 2)
        TSKIP("device offers one queue pair");
    if (tx->queue != 3 || ctrl->queue <= 3 || ctrl->size < 3)
        TSKIP("transmitq2 and the control queue are unavailable");
    control = ctrl;
    return net_rx_with_sync(dev, tx, check);
}

REGISTER_TEST_DUAL_Q_REQUIRES(N0049, VIRTIO_PCI_DEVICE_NET, test,
                              "TX on transmitq2 reaches the host intact",
                              VIRTIO_SPEC_V1_2, "5.1.6.5.5", 3,
                              (1ULL << VIRTIO_F_VERSION_1) |
                              (1ULL << VIRTIO_NET_F_MQ) |
                              (1ULL << VIRTIO_NET_F_CTRL_VQ), 5);
