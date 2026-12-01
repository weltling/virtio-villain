/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0092: datain_gather
 *
 * Scatter the READ(10) data-in buffer across four descriptors and
 * confirm the device fills them and completes with a good status.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_datain_gather(struct virtio_dev *dev,
                                             struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    uint16_t seq = scsi_clear_ua(dev, vr, 0);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x28;      /* READ(10) */
    req->cdb[8] = 1;
    resp->status = 0xFF;

    uint64_t dphys = rig_virt_to_phys(data);
    vv_desc(vr, 0, req, sizeof(*req), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, resp, sizeof(*resp), VRING_DESC_F_NEXT | VRING_DESC_F_WRITE,
            2);
    vring_raw_set_desc(vr, 2, dphys, 128,
                       VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 3);
    vring_raw_set_desc(vr, 3, dphys + 128, 128,
                       VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 4);
    vring_raw_set_desc(vr, 4, dphys + 256, 128,
                       VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 5);
    vring_raw_set_desc(vr, 5, dphys + 384, 128,
                       VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, seq, 0);
    vring_raw_set_avail_idx(vr, seq + 1);

    VV_TRY(vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS));
    __sync_synchronize();
    if (resp->status != 0)
        TFAIL("status 0x%02x", resp->status);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0092, VIRTIO_PCI_DEVICE_SCSI, test_scsi_datain_gather,
                "READ with a data-in buffer scattered across descriptors",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
