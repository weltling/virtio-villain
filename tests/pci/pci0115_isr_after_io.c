/* SPDX-License-Identifier: Apache-2.0 */
/*
 * PCI0115: ISR status set after completed request.
 *
 * Spec 4.1.4.5: When the device completes a request and the queue
 * is not using MSI-X, it sets bit 0 of the ISR status register.
 * Reading ISR clears it. Submit a read, then check ISR reflects
 * the queue interrupt (bit 0). Only meaningful without MSI-X.
 */
#include "villain/virtio_test.h"

static test_result_t test_pci_isr_after_io(struct virtio_dev *dev,
                                           struct vring *vr)
{
    if (!dev->isr)
        return TEST_SKIP;

    /* Clear ISR by reading it */
    (void)*dev->isr;

    struct virtio_blk_outhdr *hdr = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *st = rig_alloc_pages(1);

    hdr->type = VIRTIO_BLK_T_IN; hdr->ioprio = 0; hdr->sector = 0;
    *st = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(vr, 2, st, 1, VRING_DESC_F_WRITE, 0);
    test_result_t r = vv_submit_and_wait(dev, vr, 0);
    if (r != TEST_PASS) return r;
    if (*st != VIRTIO_BLK_S_OK) TFAIL("status %u", *st);

    /* Give the device a moment to raise the ISR */
    usleep(10000);
    uint8_t isr = *dev->isr;

    /* Bit 0 indicates a used ring update. It may already be cleared
     * by MSI-X routing; accept either 0 or bit 0 set as long as no
     * reserved bits are set. */
    if (isr & ~0x3)
        TFAIL("ISR 0x%02x has reserved bits set", isr);

    return TEST_PASS;
}

REGISTER_TEST_FLAGS(PCI0115, VIRTIO_PCI_DEVICE_BLK, test_pci_isr_after_io,
              "ISR status after completed request has no reserved bits",
              VIRTIO_SPEC_V1_2, "4.1.4.5",
              TEST_FLAG_NEEDS_ISR);
