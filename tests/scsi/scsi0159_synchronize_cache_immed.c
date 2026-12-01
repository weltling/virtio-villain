/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0159: synchronize_cache_immed
 *
 * SYNCHRONIZE CACHE(10) with the immediate bit returns a defined status
 * once the power-on UNIT ATTENTION is cleared.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_sync_immed(struct virtio_dev *dev,
                                          struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);

    uint16_t seq = scsi_clear_ua(dev, vr, 0);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x35;      /* SYNCHRONIZE CACHE(10) */
    req->cdb[1] = 0x02;      /* immediate */

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, NULL, 0, SCSI_DATA_NONE, seq));
    __sync_synchronize();
    if (resp->response != VIRTIO_SCSI_S_OK)
        TFAIL("response 0x%02x", resp->response);
    if (!scsi_status_defined(resp->status))
        TFAIL("status 0x%02x", resp->status);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0159, VIRTIO_PCI_DEVICE_SCSI, test_scsi_sync_immed,
                "SYNCHRONIZE CACHE(10) immediate returns a defined status",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
