/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0033: net_ctrl_ack_not_writable
 *
 * Send a control queue command where the ack byte descriptor is marked
 * as device-readable (not writable). The device must not write through
 * a descriptor the guest hasn't made writable.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_ctrl_ack_ro(struct virtio_dev *dev,
                                          struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ))
        return TEST_SKIP;

    struct virtio_net_ctrl_hdr *hdr = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *ack = rig_alloc_pages(1);

    hdr->class = VIRTIO_NET_CTRL_RX;
    hdr->command = VIRTIO_NET_CTRL_RX_PROMISC;
    *data = 1; /* enable promisc */
    *ack = 0xCC; /* canary */

    uint64_t ack_phys = rig_virt_to_phys(ack);

    /* hdr (readable) -> data (readable) -> ack (readable - WRONG!) */
    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 1, VRING_DESC_F_NEXT, 2);
    vring_raw_set_desc(vr, 2, ack_phys, 1, 0, 0); /* no WRITE flag */

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(N0033, VIRTIO_PCI_DEVICE_NET, test_net_ctrl_ack_ro,
              "CTRL command with non-writable ack descriptor",
              VIRTIO_SPEC_V1_2, "5.1.6.5", VV_QUEUE_LAST,
              (1ULL << VIRTIO_NET_F_CTRL_VQ), 0);
