/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0012: net_ctrl_mac_no_feature
 *
 * Issue VIRTIO_NET_CTRL_MAC commands without negotiating the
 * VIRTIO_NET_F_CTRL_MAC_ADDR feature. Spec 5.1.6.5.2.2: driver
 * MUST NOT issue CTRL_MAC class commands without the feature.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_ctrl_mac_no_feature(struct virtio_dev *dev,
                                                  struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ))
        return TEST_SKIP;

    struct virtio_net_ctrl_hdr *ctrl = rig_alloc_pages(1);
    uint8_t *mac_data = (uint8_t *)ctrl + sizeof(*ctrl);
    uint8_t *status = rig_alloc_pages(1);

    /* MAC address set command without negotiating feature */
    ctrl->class = VIRTIO_NET_CTRL_MAC;
    ctrl->command = VIRTIO_NET_CTRL_MAC_ADDR_SET;
    /* 6-byte MAC address */
    mac_data[0] = 0x02;
    mac_data[1] = 0xDE;
    mac_data[2] = 0xAD;
    mac_data[3] = 0xBE;
    mac_data[4] = 0xEF;
    mac_data[5] = 0x01;

    uint64_t ctrl_phys = rig_virt_to_phys(ctrl);

    vring_raw_set_desc(vr, 0, ctrl_phys, sizeof(*ctrl),
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, ctrl_phys + sizeof(*ctrl), 6,
                       VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(N0012, VIRTIO_PCI_DEVICE_NET, test_net_ctrl_mac_no_feature,
              "CTRL_MAC command without MAC feature",
              VIRTIO_SPEC_V1_2, "5.1.6.5", VV_QUEUE_LAST,
              (1ULL << VIRTIO_NET_F_CTRL_VQ), 0);
