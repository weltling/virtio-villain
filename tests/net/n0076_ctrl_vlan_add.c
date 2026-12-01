/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0076: net_ctrl_vlan_add
 *
 * Send VIRTIO_NET_CTRL_VLAN ADD command to add a VLAN to the filter.
 * Spec 5.1.6.5.3: If VIRTIO_NET_F_CTRL_VLAN is negotiated, the
 * driver can filter by VLAN ID.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_ctrl_vlan_add(struct virtio_dev *dev)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ) ||
        !virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VLAN))
        return TEST_SKIP;

    struct vring ctrl_vr;
    vring_alloc(&ctrl_vr, 64);
    vring_attach(dev, &ctrl_vr, 2);

    struct virtio_net_ctrl_hdr *hdr = rig_alloc_pages(1);
    uint16_t *vlan_id = rig_alloc_pages(1);
    uint8_t *ack = rig_alloc_pages(1);

    hdr->class = VIRTIO_NET_CTRL_VLAN;
    hdr->command = VIRTIO_NET_CTRL_VLAN_ADD;
    *vlan_id = 100;  /* VLAN ID 100 */
    *ack = 0xFF;

    vv_desc(&ctrl_vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(&ctrl_vr, 1, vlan_id, sizeof(*vlan_id), VRING_DESC_F_NEXT, 2);
    vv_desc(&ctrl_vr, 2, ack, 1, VRING_DESC_F_WRITE, 0);

    vring_raw_set_avail(&ctrl_vr, 0, 0);
    vring_raw_set_avail_idx(&ctrl_vr, 1);

    return vv_kick_and_wait(dev, &ctrl_vr, 2, VV_TIMEOUT_MS);
}

REGISTER_TEST_DEV_REQUIRES(N0076, VIRTIO_PCI_DEVICE_NET, test_net_ctrl_vlan_add,
                  "Control VQ: add VLAN filter",
                  VIRTIO_SPEC_V1_2, "5.1.6.5.3",
                  (1ULL << VIRTIO_NET_F_CTRL_VQ) |
                  (1ULL << VIRTIO_NET_F_CTRL_VLAN), 0);
