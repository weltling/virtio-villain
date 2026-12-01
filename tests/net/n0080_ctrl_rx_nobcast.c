/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0080: net_ctrl_rx_nobcast
 *
 * Send VIRTIO_NET_CTRL_RX NOBCAST command via the control virtqueue.
 * Spec 5.1.6.5.1: If VIRTIO_NET_F_CTRL_RX is negotiated, the driver
 * can disable broadcast reception.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_ctrl_rx_nobcast(struct virtio_dev *dev,
                                              struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ) ||
        !virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_RX))
        return TEST_SKIP;

    struct vring ctrl_vr;
    vring_alloc(&ctrl_vr, 64);
    vring_attach(dev, &ctrl_vr, 2);

    struct virtio_net_ctrl_hdr *hdr = rig_alloc_pages(1);
    uint8_t *on_off = rig_alloc_pages(1);
    uint8_t *ack = rig_alloc_pages(1);

    hdr->class = VIRTIO_NET_CTRL_RX;
    hdr->command = VIRTIO_NET_CTRL_RX_NOBCAST;
    *on_off = 1;  /* enable no-broadcast filter */
    *ack = 0xFF;

    vv_desc(&ctrl_vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(&ctrl_vr, 1, on_off, 1, VRING_DESC_F_NEXT, 2);
    vv_desc(&ctrl_vr, 2, ack, 1, VRING_DESC_F_WRITE, 0);

    vring_raw_set_avail(&ctrl_vr, 0, 0);
    vring_raw_set_avail_idx(&ctrl_vr, 1);

    (void)vr;
    return vv_kick_and_wait(dev, &ctrl_vr, 2, VV_TIMEOUT_MS);
}

REGISTER_TEST_REQUIRES(N0080, VIRTIO_PCI_DEVICE_NET, test_net_ctrl_rx_nobcast,
              "Control VQ: disable broadcast reception",
              VIRTIO_SPEC_V1_2, "5.1.6.5.1",
              (1ULL << VIRTIO_NET_F_CTRL_VQ) |
              (1ULL << VIRTIO_NET_F_CTRL_RX), 0);
