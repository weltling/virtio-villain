/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0231: read10_lun1_4k
 *
 * READ(10) of one 4096-byte block from LUN 1 returns a good status,
 * exercising the non 512 logical block geometry.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_read10_lun1(struct virtio_dev *dev,
                                           struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    scsi_set_lun(req->lun, 0, 1);
    req->cdb[0] = 0x00;      /* TEST UNIT READY clears UA */
    scsi_do_cmd(dev, vr, req, resp, NULL, 0, SCSI_DATA_NONE, 0);

    memset(req, 0, sizeof(*req));
    scsi_set_lun(req->lun, 0, 1);
    req->cdb[0] = 0x28;      /* READ(10) */
    req->cdb[8] = 1;         /* one 4096-byte block */

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, data, 4096, SCSI_DATA_IN, 1));
    __sync_synchronize();
    if (resp->status != 0)
        TFAIL("status 0x%02x", resp->status);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0231, VIRTIO_PCI_DEVICE_SCSI, test_scsi_read10_lun1,
                "READ(10) of a 4K block from LUN 1 returns good status",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
