/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0158: ctrl VLAN del after add.
 *
 * Spec 5.1.6.5.3: Send CTRL_VLAN_ADD for ID 100, then
 * CTRL_VLAN_DEL for the same ID. Both must return VIRTIO_NET_OK.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_vlan_del(struct virtio_dev *dev, struct vring *vr)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VLAN))
        return TEST_SKIP;
    if (!(cfg->device_feature & (1U << VIRTIO_NET_F_CTRL_VQ)))
        return TEST_SKIP;

    struct virtio_net_ctrl_hdr *hdr = rig_alloc_pages(1);
    uint16_t *vid = rig_alloc_pages(1);
    uint8_t *ack = rig_alloc_pages(1);

    /* ADD */
    hdr->class = VIRTIO_NET_CTRL_VLAN;
    hdr->command = VIRTIO_NET_CTRL_VLAN_ADD;
    *vid = 100; *ack = 0xFF;
    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, vid, 2, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, ack, 1, VRING_DESC_F_WRITE, 0);
    test_result_t r = vv_submit_and_wait(dev, vr, 0);
    if (r != TEST_PASS) return r;
    if (*ack != VIRTIO_NET_OK) TFAIL("add ack %u", *ack);

    /* DEL */
    hdr->command = VIRTIO_NET_CTRL_VLAN_DEL;
    *ack = 0xFF;
    vring_raw_set_avail(vr, 1, 0);
    vring_raw_set_avail_idx(vr, 2);
    r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;
    if (*ack != VIRTIO_NET_OK) TFAIL("del ack %u", *ack);

    return TEST_PASS;
}

REGISTER_TEST_Q_REQUIRES(N0158, VIRTIO_PCI_DEVICE_NET, test_net_vlan_del,
              "CTRL VLAN add then delete same ID",
              VIRTIO_SPEC_V1_2, "5.1.6.5.3", VV_QUEUE_LAST,
              (1ULL << VIRTIO_NET_F_CTRL_VLAN) |
              (1ULL << VIRTIO_NET_F_CTRL_VQ), 0);
