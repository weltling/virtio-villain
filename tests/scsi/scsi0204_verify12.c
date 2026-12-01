/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0204: verify12
 *
 * VERIFY(12) with the byte check bit clear performs a medium verify and
 * returns a good status once the power-on UNIT ATTENTION is cleared.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_verify12(struct virtio_dev *dev,
                                        struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);

    uint16_t seq = scsi_clear_ua(dev, vr, 0);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0xAF;      /* VERIFY(12) */
    req->cdb[9] = 1;         /* verify one block */

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, NULL, 0, SCSI_DATA_NONE, seq));
    __sync_synchronize();
    if (resp->status != 0)
        TFAIL("status 0x%02x", resp->status);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0204, VIRTIO_PCI_DEVICE_SCSI, test_scsi_verify12,
                "VERIFY(12) medium verify returns good status",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
