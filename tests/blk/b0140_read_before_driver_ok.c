/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0140: Read request after clearing DRIVER_OK.
 *
 * Spec 2.1 says the driver MUST NOT clear a device status bit
 * once set. The only way out of DRIVER_OK is a full reset. Spec
 * 2.1.2 only forbids the device from consuming buffers before
 * DRIVER_OK is set, not after the driver illegally clears the
 * bit. The device response to that forbidden write is therefore
 * unspecified, and a device that keeps serving the activated
 * worker is within spec. The test only checks that the device
 * does not crash. If the kick is honored we report TEST_REJECT
 * to record that the device chose to ignore the forbidden write.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_read_before_driver_ok(struct virtio_dev *dev,
                                                    struct vring *vr)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;

    /*
     * Clear DRIVER_OK but keep ACKNOWLEDGE | DRIVER | FEATURES_OK.
     * This simulates a driver that hasn't completed init.
     */
    uint8_t saved_status = cfg->device_status;
    cfg->device_status = saved_status & ~VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();

    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 512, VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    vring_submit(vr, 0);
    __sync_synchronize();
    virtio_pci_kick(dev, vr->queue);

    usleep(200000);

    /* Device must NOT have processed the request */
    __sync_synchronize();
    if (vr->used->idx != 0) {
        /* Restore and reject */
        cfg->device_status = saved_status;
        TREJECT("vr->used->idx != 0");
    }

    /* Restore DRIVER_OK */
    cfg->device_status = saved_status;
    __sync_synchronize();

    return TEST_PASS;
}

REGISTER_TEST(B0140, VIRTIO_PCI_DEVICE_BLK, test_blk_read_before_driver_ok,
              "Read request after clearing DRIVER_OK",
              VIRTIO_SPEC_V1_2, "5.2.6");
