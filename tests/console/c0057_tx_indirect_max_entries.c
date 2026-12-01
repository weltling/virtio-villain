/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0057: tx_indirect_max_entries
 *
 * With VIRTIO_F_INDIRECT_DESC negotiated a transmit request uses a
 * full indirect table of readable entries. The device must gather the
 * whole table without overrunning it.
 */
#include "villain/virtio_test.h"

#define ENTRIES 16

static test_result_t test_console_tx_indirect_max_entries(struct virtio_dev *dev,
                                                          struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_F_INDIRECT_DESC))
        return TEST_SKIP;

    struct vring_desc *itab = rig_alloc_pages(1);
    uint8_t *buf = rig_alloc_pages(1);
    memset(buf, 0x41, 4096);

    for (int i = 0; i < ENTRIES; i++) {
        uint16_t last = i == ENTRIES - 1;
        itab[i].addr = rig_virt_to_phys(buf + (i * 128 % 4096));
        itab[i].len = 128;
        itab[i].flags = last ? 0 : VRING_DESC_F_NEXT;
        itab[i].next = last ? 0 : i + 1;
    }

    vv_desc(vr, 0, itab, ENTRIES * sizeof(struct vring_desc),
            VRING_DESC_F_INDIRECT, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q_REQUIRES(C0057, VIRTIO_PCI_DEVICE_CONSOLE,
                         test_console_tx_indirect_max_entries,
                         "Console transmit indirect using a full entry set",
                         VIRTIO_SPEC_V1_2, "2.7.7", 1,
                         (1ULL << VIRTIO_F_INDIRECT_DESC), 0);
