/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0156: request_sense_descriptor
 *
 * REQUEST SENSE with the descriptor format bit returns a good status
 * and a sense buffer with a valid response code once the power-on UNIT
 * ATTENTION is cleared.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_request_sense_desc(struct virtio_dev *dev,
                                                  struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    uint16_t seq = scsi_clear_ua(dev, vr, 0);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x03;      /* REQUEST SENSE */
    req->cdb[1] = 0x01;      /* descriptor format */
    req->cdb[4] = 32;
    data[0] = 0x00;

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, data, 32, SCSI_DATA_IN, seq));
    __sync_synchronize();
    if (resp->status != 0)
        TFAIL("status 0x%02x", resp->status);
    if ((data[0] & 0x70) != 0x70)
        TFAIL("sense response code 0x%02x", data[0]);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0156, VIRTIO_PCI_DEVICE_SCSI, test_scsi_request_sense_desc,
                "REQUEST SENSE descriptor format returns a valid code",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
