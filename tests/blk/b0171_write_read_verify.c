/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0171: write_read_verify
 *
 * Write a known pattern to sector 0, then read it back and verify
 * every byte matches. This is the basic data integrity roundtrip
 * that spec 5.2.6.2 implies: the device must faithfully store and
 * return submitted data.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_write_read_verify(struct virtio_dev *dev,
                                                struct vring *vr)
{
    /* Write a known pattern */
    struct virtio_blk_outhdr *whdr = blk_hdr(VIRTIO_BLK_T_OUT, 0);
    uint8_t *wdata = rig_alloc_pages(1);
    uint8_t *wst = rig_alloc_pages(1);

    for (int i = 0; i < 512; i++)
        wdata[i] = (uint8_t)(i ^ 0xA5);
    *wst = 0xFF;

    vv_desc(vr, 0, whdr, sizeof(*whdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, wdata, 512, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, wst, 1, VRING_DESC_F_WRITE, 0);

    test_result_t r = vv_submit_and_wait(dev, vr, 0);
    if (r != TEST_PASS)
        return r;
    if (*wst != VIRTIO_BLK_S_OK)
        TFAIL("write status %u", *wst);

    /* Read it back */
    struct virtio_blk_outhdr *rhdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *rdata = rig_alloc_pages(1);
    uint8_t *rst = rig_alloc_pages(1);

    *rst = 0xFF;

    vv_desc(vr, 0, rhdr, sizeof(*rhdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, rdata, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(vr, 2, rst, 1, VRING_DESC_F_WRITE, 0);

    vring_raw_set_avail(vr, 1, 0);
    vring_raw_set_avail_idx(vr, 2);

    r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS)
        return r;
    if (*rst != VIRTIO_BLK_S_OK)
        TFAIL("read status %u", *rst);

    /* Verify */
    for (int i = 0; i < 512; i++) {
        uint8_t expected = (uint8_t)(i ^ 0xA5);
        if (rdata[i] != expected)
            TFAIL("byte %d: got 0x%02x, want 0x%02x",
                  i, rdata[i], expected);
    }
    return TEST_PASS;
}

REGISTER_TEST(B0171, VIRTIO_PCI_DEVICE_BLK, test_blk_write_read_verify,
              "Write then read back verifies data integrity",
              VIRTIO_SPEC_V1_2, "5.2.6.2");
