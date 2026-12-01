/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0079: net_ctrl_invalid_class
 *
 * Send a control virtqueue command with an invalid class number.
 * Spec 5.1.6.5: The device MUST return VIRTIO_NET_ERR for
 * unrecognized class values rather than crashing.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_ctrl_invalid_class(struct virtio_dev *dev,
                                                 struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ))
        return TEST_SKIP;

    struct virtio_net_ctrl_hdr *hdr = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *ack = rig_alloc_pages(1);

    hdr->class = 0xFF;   /* invalid class */
    hdr->command = 0x00;
    *data = 0;
    *ack = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 1, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, ack, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(N0079, VIRTIO_PCI_DEVICE_NET, test_net_ctrl_invalid_class,
              "Control VQ: invalid class number",
              VIRTIO_SPEC_V1_2, "5.1.6.5", VV_QUEUE_LAST,
              (1ULL << VIRTIO_NET_F_CTRL_VQ), 0);
