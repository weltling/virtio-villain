/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0217: write all-0xFF pattern then read verify.
 *
 * Write 512 bytes of 0xFF to sector 0, read back, verify all bytes
 * are 0xFF. Tests the device handles the all-ones pattern without
 * confusing it with uninitialized memory.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_ff(struct virtio_dev *dev, struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *st = rig_alloc_pages(1);

    hdr->type = VIRTIO_BLK_T_OUT; hdr->ioprio = 0; hdr->sector = 0;
    memset(data, 0xFF, 512); *st = 0xFF;
    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 512, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, st, 1, VRING_DESC_F_WRITE, 0);
    test_result_t r = vv_submit_and_wait(dev, vr, 0);
    if (r != TEST_PASS) return r;
    if (*st != VIRTIO_BLK_S_OK) TFAIL("write status %u", *st);

    hdr->type = VIRTIO_BLK_T_IN;
    memset(data, 0, 512); *st = 0xFF;
    vv_desc(vr, 1, data, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vring_raw_set_avail(vr, 1, 0);
    vring_raw_set_avail_idx(vr, 2);
    r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;
    if (*st != VIRTIO_BLK_S_OK) TFAIL("read status %u", *st);

    for (int i = 0; i < 512; i++)
        if (data[i] != 0xFF)
            TFAIL("byte %d: 0x%02x != 0xFF", i, data[i]);

    return TEST_PASS;
}

REGISTER_TEST(B0217, VIRTIO_PCI_DEVICE_BLK, test_blk_ff,
              "Write all 0xFF then read verify",
              VIRTIO_SPEC_V1_2, "5.2.6.2");
