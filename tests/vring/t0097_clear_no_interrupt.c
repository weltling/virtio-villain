/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T0097: clear NO_INTERRUPT and verify next request fires ISR
 *
 * Spec 2.7.7 makes VRING_AVAIL_F_NO_INTERRUPT a driver hint. When
 * the driver later clears the bit, subsequent completions must
 * raise the queue interrupt again. Submit a request with the bit
 * set, drain the ISR, then submit another with the bit cleared
 * and verify ISR queue bit is set.
 */
#include "villain/virtio_test.h"

static int submit_read(struct virtio_dev *dev, struct vring *vr,
                       uint16_t base, uint16_t avail_slot)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *st = rig_alloc_pages(1);
    *st = 0xFF;

    vv_desc(vr, base, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, base + 1);
    vv_desc(vr, base + 1, data, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE,
            base + 2);
    vv_desc(vr, base + 2, st, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, avail_slot, base);
    vring_raw_set_avail_idx(vr, avail_slot + 1);

    return vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS) == TEST_PASS ? 0 : -1;
}

static test_result_t test_clear_no_interrupt(struct virtio_dev *dev,
                                             struct vring *vr)
{
    if (!dev->isr)
        return TEST_SKIP;

    /* Suppress, submit, drain ISR */
    vr->avail->flags = VRING_AVAIL_F_NO_INTERRUPT;
    __sync_synchronize();
    if (submit_read(dev, vr, 0, 0) < 0)
        TFAIL("submit_read(dev, vr, 0, 0) < 0");
    (void)*dev->isr;
    __sync_synchronize();

    /* Clear the bit, submit again, ISR queue bit must be set */
    vr->avail->flags = 0;
    __sync_synchronize();
    usleep(1000); /* let device observe the cleared flag */
    if (submit_read(dev, vr, 3, 1) < 0)
        TFAIL("submit_read(dev, vr, 3, 1) < 0");

    __sync_synchronize();
    uint8_t isr = *dev->isr;
    if (!(isr & VIRTIO_PCI_ISR_QUEUE))
        TREJECT("!(isr & VIRTIO_PCI_ISR_QUEUE)");

    return TEST_PASS;
}

REGISTER_TEST_FLAGS(T0097, VIRTIO_PCI_DEVICE_BLK, test_clear_no_interrupt,
              "clearing NO_INTERRUPT lets next completion raise ISR",
              VIRTIO_SPEC_V1_2, "2.7.7",
              TEST_FLAG_NEEDS_ISR);
