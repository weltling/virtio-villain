/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0226: gathered write from three descriptors verify.
 *
 * Write 512 bytes assembled from three readable descriptors of
 * 100, 300, and 112 bytes, then read the sector back in one
 * descriptor and verify the concatenated data. Tests the device
 * read side gather across a descriptor chain.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_gather_write(struct virtio_dev *dev,
                                           struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = rig_alloc_pages(1);
    uint8_t *w0 = rig_alloc_pages(1);
    uint8_t *w1 = rig_alloc_pages(1);
    uint8_t *w2 = rig_alloc_pages(1);
    uint8_t *st = rig_alloc_pages(1);

    for (int i = 0; i < 100; i++) w0[i] = (uint8_t)(i ^ 0x71);
    for (int i = 0; i < 300; i++) w1[i] = (uint8_t)((i + 100) ^ 0x71);
    for (int i = 0; i < 112; i++) w2[i] = (uint8_t)((i + 400) ^ 0x71);
    *st = 0xFF;

    /* WRITE gathered from three data descriptors */
    hdr->type = VIRTIO_BLK_T_OUT; hdr->ioprio = 0; hdr->sector = 0;
    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, w0, 100, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, w1, 300, VRING_DESC_F_NEXT, 3);
    vv_desc(vr, 3, w2, 112, VRING_DESC_F_NEXT, 4);
    vv_desc(vr, 4, st, 1, VRING_DESC_F_WRITE, 0);
    test_result_t r = vv_submit_and_wait(dev, vr, 0);
    if (r != TEST_PASS) return r;
    if (*st != VIRTIO_BLK_S_OK) TFAIL("write status %u", *st);

    /* READ back in one descriptor */
    uint8_t *rd = rig_alloc_pages(1);
    memset(rd, 0, 512); *st = 0xFF;
    hdr->type = VIRTIO_BLK_T_IN;
    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, rd, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(vr, 2, st, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 1, 0);
    vring_raw_set_avail_idx(vr, 2);
    r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;
    if (*st != VIRTIO_BLK_S_OK) TFAIL("read status %u", *st);

    for (int i = 0; i < 512; i++)
        if (rd[i] != (uint8_t)(i ^ 0x71))
            TFAIL("byte %d: 0x%02x != 0x%02x", i, rd[i], (uint8_t)(i ^ 0x71));

    return TEST_PASS;
}

REGISTER_TEST(B0226, VIRTIO_PCI_DEVICE_BLK, test_blk_gather_write,
              "Gathered write from three descriptors verify",
              VIRTIO_SPEC_V1_2, "5.2.6.2");
