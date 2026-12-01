/* SPDX-License-Identifier: Apache-2.0 */
/*
 * B0080: GET_ID request with header type on a different queue
 *
 * Spec 5.2.6: GET_ID returns 20-byte serial. Submit GET_ID on
 * queue 1 (if MQ available) to test device handles the request
 * type regardless of which request queue processes it.
 */
#include "villain/virtio_test.h"

static test_result_t test_blk_get_id_alt_queue(struct virtio_dev *dev)
{
    volatile struct virtio_pci_common_cfg *cfg = dev->common;
    uint16_t nq = cfg->num_queues;
    if (nq < 2)
        return TEST_SKIP;

    struct vring q1vr;
    vring_alloc(&q1vr, 16);
    vring_attach(dev, &q1vr, 1);

    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_GET_ID, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    vv_desc(&q1vr, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(&q1vr, 1, data, 20, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(&q1vr, 2, status, 1, VRING_DESC_F_WRITE, 0);

    vring_raw_set_avail(&q1vr, 0, 0);
    vring_raw_set_avail_idx(&q1vr, 1);

    return vv_kick_and_wait(dev, &q1vr, 1, VV_TIMEOUT_MS);
}

REGISTER_TEST_DEV(B0080, VIRTIO_PCI_DEVICE_BLK, test_blk_get_id_alt_queue,
                  "GET_ID request on alternate queue (queue 1)",
                  VIRTIO_SPEC_V1_2, "5.2.6");
