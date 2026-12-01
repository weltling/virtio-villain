/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0174: flush_then_write_ordering
 *
 * Spec 5.2.6.2: A FLUSH makes all prior completed writes stable.
 * Submit WRITE sector 0, wait for completion, submit FLUSH, wait,
 * then submit WRITE sector 1, wait. Immediately read both sectors
 * back to verify the first write persisted through the flush and
 * the second write completed after it.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_flush_ordering(struct virtio_dev *dev,
                                             struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_BLK_F_FLUSH))
        return TEST_SKIP;

    /* Step 1: WRITE sector 0 with pattern 0xAA */
    struct virtio_blk_outhdr *h1 = rig_alloc_pages(1);
    uint8_t *d1 = rig_alloc_pages(1);
    uint8_t *s1 = rig_alloc_pages(1);
    h1->type = VIRTIO_BLK_T_OUT; h1->ioprio = 0; h1->sector = 0;
    memset(d1, 0xAA, 512); *s1 = 0xFF;

    vv_desc(vr, 0, h1, sizeof(*h1), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, d1, 512, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, s1, 1, VRING_DESC_F_WRITE, 0);
    test_result_t r = vv_submit_and_wait(dev, vr, 0);
    if (r != TEST_PASS) return r;
    if (*s1 != VIRTIO_BLK_S_OK) TFAIL("write0 status %u", *s1);

    /* Step 2: FLUSH */
    struct virtio_blk_outhdr *hf = rig_alloc_pages(1);
    uint8_t *sf = rig_alloc_pages(1);
    hf->type = VIRTIO_BLK_T_FLUSH; hf->ioprio = 0; hf->sector = 0;
    *sf = 0xFF;

    vv_desc(vr, 0, hf, sizeof(*hf), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, sf, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 1, 0);
    vring_raw_set_avail_idx(vr, 2);

    r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;
    if (*sf != VIRTIO_BLK_S_OK) TFAIL("flush status %u", *sf);

    /* Step 3: WRITE sector 1 with pattern 0xBB */
    struct virtio_blk_outhdr *h2 = rig_alloc_pages(1);
    uint8_t *d2 = rig_alloc_pages(1);
    uint8_t *s2 = rig_alloc_pages(1);
    h2->type = VIRTIO_BLK_T_OUT; h2->ioprio = 0; h2->sector = 1;
    memset(d2, 0xBB, 512); *s2 = 0xFF;

    vv_desc(vr, 0, h2, sizeof(*h2), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, d2, 512, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, s2, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 2, 0);
    vring_raw_set_avail_idx(vr, 3);

    r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;
    if (*s2 != VIRTIO_BLK_S_OK) TFAIL("write1 status %u", *s2);

    /* Step 4: READ both sectors and verify patterns */
    struct virtio_blk_outhdr *hr = rig_alloc_pages(1);
    uint8_t *dr = rig_alloc_pages(1);
    uint8_t *sr = rig_alloc_pages(1);
    hr->type = VIRTIO_BLK_T_IN; hr->ioprio = 0; hr->sector = 0;
    memset(dr, 0, 512); *sr = 0xFF;

    vv_desc(vr, 0, hr, sizeof(*hr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, dr, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(vr, 2, sr, 1, VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, 3, 0);
    vring_raw_set_avail_idx(vr, 4);

    r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;
    if (*sr != VIRTIO_BLK_S_OK) TFAIL("read0 status %u", *sr);

    for (int i = 0; i < 512; i++) {
        if (dr[i] != 0xAA)
            TFAIL("sector0 byte %d: 0x%02x != 0xAA", i, dr[i]);
    }

    /* Read sector 1 */
    hr->sector = 1;
    memset(dr, 0, 512); *sr = 0xFF;
    vring_raw_set_avail(vr, 4, 0);
    vring_raw_set_avail_idx(vr, 5);

    r = vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS) return r;
    if (*sr != VIRTIO_BLK_S_OK) TFAIL("read1 status %u", *sr);

    for (int i = 0; i < 512; i++) {
        if (dr[i] != 0xBB)
            TFAIL("sector1 byte %d: 0x%02x != 0xBB", i, dr[i]);
    }
    return TEST_PASS;
}

REGISTER_TEST_REQUIRES(B0174, VIRTIO_PCI_DEVICE_BLK,
              test_blk_flush_ordering,
              "Write, flush, write: verify ordering and data persist",
              VIRTIO_SPEC_V1_2, "5.2.6.2",
              (1ULL << VIRTIO_BLK_F_FLUSH), 0);
