/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0174: dataout_short_buffer
 *
 * Provide a data-out buffer shorter than the WRITE transfer and confirm
 * the device reports an overrun rather than reading past the buffer.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_dataout_short(struct virtio_dev *dev,
                                             struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    uint16_t seq = scsi_clear_ua(dev, vr, 0);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x2A;      /* WRITE(10) */
    req->cdb[5] = 30;
    req->cdb[8] = 1;         /* one block, 512 bytes */
    resp->response = 0xFF;

    vv_desc(vr, 0, req, sizeof(*req), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, data, 256, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, resp, sizeof(*resp), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, seq, 0);
    vring_raw_set_avail_idx(vr, seq + 1);

    VV_TRY(vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS));
    __sync_synchronize();
    if (resp->response != VIRTIO_SCSI_S_OVERRUN)
        TFAIL("response 0x%02x, expected overrun", resp->response);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0174, VIRTIO_PCI_DEVICE_SCSI, test_scsi_dataout_short,
                "WRITE from a short data-out buffer reports an overrun",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
