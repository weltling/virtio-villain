/* SPDX-License-Identifier: Apache-2.0 */
/*
 * T0009: desc_write_flag_wrong_read
 *
 * Submit a virtio-blk read request where the data buffer descriptor is
 * marked as device-readable (missing VRING_DESC_F_WRITE). The spec says
 * the device writes data into writable descriptors; a readable data
 * buffer means the device has nowhere to place the read result.
 *
 * A VMM that ignores the flag may write into guest memory that the
 * driver intended as read-only, or it may crash trying to validate
 * the request layout.
 *
 * Correct behavior: reject the request (put an error status in the
 * used ring) or at minimum not corrupt memory.
 */
#include "villain/virtio_test.h"

static test_result_t test_desc_write_flag_wrong(struct virtio_dev *dev,
                                                struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    memset(data, 0xAA, 512);
    *status = 0xFF;

    /*
     * Descriptor chain:
     *   [0] header (readable) - correct
     *   [1] data buffer (readable!) - WRONG, should be writable for IN
     *   [2] status byte (writable) - correct
     */
    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, rig_virt_to_phys(data), 512,
                       VRING_DESC_F_NEXT, 2); /* missing WRITE flag */
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(T0009, VIRTIO_PCI_DEVICE_BLK, test_desc_write_flag_wrong,
              "Data descriptor missing WRITE flag on read",
              VIRTIO_SPEC_V1_2, "2.7.5");
