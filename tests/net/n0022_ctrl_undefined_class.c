/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0022: net_ctrl_undefined_class
 *
 * Submit a control queue command with an undefined class value (0xFF).
 * The device should reject or ignore unknown control classes rather
 * than crashing or executing arbitrary handler code.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_ctrl_undefined_class(struct virtio_dev *dev,
                                                   struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_NET_F_CTRL_VQ))
        return TEST_SKIP;

    struct virtio_net_ctrl_hdr *ctrl = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    /* Undefined class 0xFF, command 0 */
    ctrl->class = 0xFF;
    ctrl->command = 0;
    *status = 0xFF;

    uint64_t ctrl_phys = rig_virt_to_phys(ctrl);
    uint64_t status_phys = rig_virt_to_phys(status);

    /* Control command: header (readable) -> status (writable) */
    vring_raw_set_desc(vr, 0, ctrl_phys, sizeof(*ctrl), VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, status_phys, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(N0022, VIRTIO_PCI_DEVICE_NET, test_net_ctrl_undefined_class,
              "Control queue command with undefined class",
              VIRTIO_SPEC_V1_2, "5.1.6.5", VV_QUEUE_LAST,
              (1ULL << VIRTIO_NET_F_CTRL_VQ), 0);
