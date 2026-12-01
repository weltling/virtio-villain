/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0213: blk_status_write_indirect
 *
 * Submit a three descriptor IN request whose status descriptor carries
 * VRING_DESC_F_INDIRECT together with VRING_DESC_F_WRITE. The header and
 * data descriptors are well formed, so the device starts parsing the
 * chain, then reaches a status slot that claims to be an indirect table
 * of one byte. That length is not a valid indirect table, so the parse
 * fails partway through. The device must decline the request and return
 * the head to the used ring without crashing or wedging the queue.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_status_write_indirect(struct virtio_dev *dev,
                                                    struct vring *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    void *data = rig_alloc_pages(1);
    void *status = rig_alloc_pages(1);

    /* Readable header, then writable data, then a status slot that sets
     * VRING_DESC_F_INDIRECT on top of VRING_DESC_F_WRITE. */
    vv_desc(vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 1024, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(vr, 2, status, 1, VRING_DESC_F_WRITE | VRING_DESC_F_INDIRECT, 0);

    vring_submit(vr, 0);

    return vv_kick_expect_reject(dev, vr, VV_TIMEOUT_MS);
}

REGISTER_TEST(B0213, VIRTIO_PCI_DEVICE_BLK, test_blk_status_write_indirect,
              "Status descriptor with WRITE and INDIRECT flags combined",
              VIRTIO_SPEC_V1_2, "5.2.6");
