/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0197: tx_indirect_unaligned
 *
 * With VIRTIO_F_INDIRECT_DESC negotiated a transmit descriptor points
 * at an indirect table whose length is not a multiple of the
 * descriptor size. Spec 2.7.5.3.1 says the length must be a multiple
 * of the descriptor size, so the device must refuse it without harm.
 */
#include "villain/virtio_test.h"

static test_result_t test_net_tx_indirect_unaligned(struct virtio_dev *dev,
                                                    struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_F_INDIRECT_DESC))
        return TEST_SKIP;

    struct virtio_net_hdr *hdr = rig_alloc_pages(1);
    struct vring_desc *indirect = rig_alloc_pages(1);

    indirect[0].addr = rig_virt_to_phys(hdr);
    indirect[0].len = sizeof(*hdr);
    indirect[0].flags = 0;
    indirect[0].next = 0;

    /* Length 17 is not a multiple of sizeof(struct vring_desc). */
    vv_desc(vr, 0, indirect, 17, VRING_DESC_F_INDIRECT, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(N0197, VIRTIO_PCI_DEVICE_NET,
                         test_net_tx_indirect_unaligned,
                         "Transmit indirect table length unaligned",
                         VIRTIO_SPEC_V1_2, "2.7.5.3.1", 1,
                         (1ULL << VIRTIO_F_INDIRECT_DESC), 0);
