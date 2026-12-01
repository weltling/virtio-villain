/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0034: mode_sense10
 *
 * MODE SENSE(10) for all pages returns a good status once the power-on
 * UNIT ATTENTION is cleared.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_mode_sense10(struct virtio_dev *dev,
                                            struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    uint16_t seq = scsi_clear_ua(dev, vr, 0);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x5A;      /* MODE SENSE(10) */
    req->cdb[2] = 0x3F;      /* all pages */
    req->cdb[8] = 192;       /* allocation length low byte */

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, data, 192, SCSI_DATA_IN, seq));
    __sync_synchronize();
    if (resp->status != 0)
        TFAIL("status 0x%02x", resp->status);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0034, VIRTIO_PCI_DEVICE_SCSI, test_scsi_mode_sense10,
                "MODE SENSE(10) returns good status",
                VIRTIO_SPEC_V1_2, "5.6.6.1", VV_QUEUE_LAST);
