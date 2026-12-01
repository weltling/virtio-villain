/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0199: tx_indirect_max_entries
 *
 * With VIRTIO_F_INDIRECT_DESC negotiated a transmit request uses a
 * full indirect table, a header entry followed by many readable
 * fragments. The device must gather the whole table without
 * overrunning it.
 */
#include "villain/virtio_test.h"

#define ENTRIES 16

static test_result_t test_net_tx_indirect_max_entries(struct virtio_dev *dev,
                                                      struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_F_INDIRECT_DESC))
        return TEST_SKIP;

    struct virtio_net_hdr *hdr = rig_alloc_pages(1);
    uint8_t *frag = rig_alloc_pages(1);
    struct vring_desc *indirect = rig_alloc_pages(1);
    memset(frag, 0x5a, 128);

    indirect[0].addr = rig_virt_to_phys(hdr);
    indirect[0].len = sizeof(*hdr);
    indirect[0].flags = VRING_DESC_F_NEXT;
    indirect[0].next = 1;
    for (int i = 1; i < ENTRIES; i++) {
        indirect[i].addr = rig_virt_to_phys(frag + (i * 128 % 4096));
        indirect[i].len = 128;
        indirect[i].flags = i == ENTRIES - 1 ? 0 : VRING_DESC_F_NEXT;
        indirect[i].next = i == ENTRIES - 1 ? 0 : i + 1;
    }

    vv_desc(vr, 0, indirect, ENTRIES * sizeof(struct vring_desc),
            VRING_DESC_F_INDIRECT, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(N0199, VIRTIO_PCI_DEVICE_NET,
                         test_net_tx_indirect_max_entries,
                         "Transmit indirect table using a full entry set",
                         VIRTIO_SPEC_V1_2, "2.7.5.3", 1,
                         (1ULL << VIRTIO_F_INDIRECT_DESC), 0);
