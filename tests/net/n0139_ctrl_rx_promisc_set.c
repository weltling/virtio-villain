/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0139: ctrl RX promisc enable via control virtqueue.
 *
 * Spec 5.1.6.5.1: When VIRTIO_NET_F_CTRL_RX is negotiated, the driver
 * may send VIRTIO_NET_CTRL_RX class with PROMISC command and a 1 byte
 * data value (1=enable, 0=disable). Send enable, verify ACK is OK.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_ctrl_promisc(struct virtio_dev *dev,
                                           struct vring *vr)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_RX))
        return TEST_SKIP;
    if (!(cfg->device_feature & (1U << VIRTIO_NET_F_CTRL_VQ)))
        return TEST_SKIP;

    struct virtio_net_ctrl_hdr *hdr = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *ack = rig_alloc_pages(1);

    hdr->class = VIRTIO_NET_CTRL_RX;
    hdr->command = VIRTIO_NET_CTRL_RX_PROMISC;
    *data = 1;  /* enable */
    *ack = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 1, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, ack, 1, VRING_DESC_F_WRITE, 0);

    VV_TRY(vv_submit_and_wait(dev, vr, 0));

    if (*ack != VIRTIO_NET_OK)
        TFAIL("ack %u, expected VIRTIO_NET_OK", *ack);

    return TEST_PASS;
}

REGISTER_TEST_Q_REQUIRES(N0139, VIRTIO_PCI_DEVICE_NET, test_net_ctrl_promisc,
              "CTRL RX promisc enable",
              VIRTIO_SPEC_V1_2, "5.1.6.5.1", VV_QUEUE_LAST,
              (1ULL << VIRTIO_NET_F_CTRL_RX) |
              (1ULL << VIRTIO_NET_F_CTRL_VQ), 0);
