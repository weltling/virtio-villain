/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0209: write_buffer
 *
 * WRITE BUFFER returns a defined status.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_write_buffer(struct virtio_dev *dev,
                                            struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    uint16_t seq = scsi_clear_ua(dev, vr, 0);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x3B;      /* WRITE BUFFER */
    req->cdb[1] = 0x02;      /* mode: data */
    req->cdb[8] = 64;        /* parameter list length low byte */

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, data, 64, SCSI_DATA_OUT, seq));
    __sync_synchronize();
    if (resp->response != VIRTIO_SCSI_S_OK)
        TFAIL("response 0x%02x", resp->response);
    if (!scsi_status_defined(resp->status))
        TFAIL("status 0x%02x", resp->status);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0209, VIRTIO_PCI_DEVICE_SCSI, test_scsi_write_buffer,
                "WRITE BUFFER returns a defined status",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
