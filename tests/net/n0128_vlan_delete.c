/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0128: CTRL VLAN_DEL with an unknown VID.
 *
 * v1.4 5.1.4: CTRL class VIRTIO_NET_CTRL_VLAN command DEL
 * removes a VID from the filter. Removing a VID that was
 * never added must complete (ack OK) or fail gracefully.
 */
#include "villain/virtio_test.h"

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VLAN))
        return TEST_SKIP;

    struct virtio_net_ctrl_hdr *h = rig_alloc_pages(1);
    uint16_t *vid = rig_alloc_pages(1);
    uint8_t *ack = rig_alloc_pages(1);
    h->class = VIRTIO_NET_CTRL_VLAN;
    h->command = VIRTIO_NET_CTRL_VLAN_DEL;
    *vid = 0x0FFE;
    *ack = 0xFF;

    vv_desc(vr, 0, h, sizeof(*h), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, vid, sizeof(*vid), VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, ack, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 0, 0);
    vring_raw_set_avail_idx(vr, 1);
    return vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
}

REGISTER_TEST_Q_REQUIRES(N0128, VIRTIO_PCI_DEVICE_NET, test,
                "VLAN_DEL with VID that was never added",
                VIRTIO_SPEC_V1_4, "5.1.4", VV_QUEUE_LAST,
                (1ULL << VIRTIO_NET_F_CTRL_VLAN), 0);
