/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0172: mode_select10
 *
 * MODE SELECT(10) with a minimal parameter header returns a defined
 * completion status.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_mode_select10(struct virtio_dev *dev,
                                             struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    uint16_t seq = scsi_clear_ua(dev, vr, 0);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x55;      /* MODE SELECT(10) */
    req->cdb[1] = 0x10;      /* page format */
    req->cdb[8] = 8;         /* parameter list length */

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, data, 8, SCSI_DATA_OUT, seq));
    __sync_synchronize();
    if (resp->response != VIRTIO_SCSI_S_OK)
        TFAIL("response 0x%02x", resp->response);
    if (!scsi_status_defined(resp->status))
        TFAIL("status 0x%02x", resp->status);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0172, VIRTIO_PCI_DEVICE_SCSI, test_scsi_mode_select10,
                "MODE SELECT(10) returns a defined status",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
