/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0045: tmf_clear_task_set
 *
 * A CLEAR TASK SET task management function completes with a defined
 * control queue response code.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_tmf_clear_task_set(struct virtio_dev *dev,
                                                  struct vring *vr)
{
    struct virtio_scsi_ctrl_tmf_req *req = rig_alloc_pages(1);
    struct virtio_scsi_ctrl_tmf_resp *resp = rig_alloc_pages(1);

    req->type = VIRTIO_SCSI_T_TMF;
    req->subtype = VIRTIO_SCSI_T_TMF_CLEAR_TASK_SET;
    scsi_set_lun(req->lun, 0, 0);

    VV_TRY(scsi_do_tmf(dev, vr, req, resp, 0));
    __sync_synchronize();
    if (!scsi_tmf_response_valid(resp->response))
        TFAIL("response 0x%02x", resp->response);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0045, VIRTIO_PCI_DEVICE_SCSI, test_scsi_tmf_clear_task_set,
                "CLEAR TASK SET returns a defined response code",
                VIRTIO_SPEC_V1_2, "5.6.6.2", 0);
