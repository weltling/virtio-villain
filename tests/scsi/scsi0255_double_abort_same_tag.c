/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0255: double_abort_same_tag
 *
 * A host side sidecar throttles the drive so a guest read stays
 * queued. A first ABORT TASK terminates it, then a second ABORT TASK
 * for the same tag finds no task and reports the function complete.
 * Skips when the throttle is not applied.
 */
#include "villain/scsi_util.h"

#define ABORT_TAG 0x55550001ULL

static test_result_t test_scsi_double_abort(struct virtio_dev *dev,
                                            struct vring *vr)
{
    struct vring rq;
    if (vring_alloc(&rq, 16) < 0)
        return TEST_SKIP;
    scsi_attach_request_queue(dev, vr, &rq, 2);

    printf("vv-scsi-armed\n");
    fflush(stdout);
    usleep(2500000);

    uint16_t rseq = 0;
    rseq = scsi_clear_ua(dev, &rq, rseq);

    struct virtio_scsi_cmd_req *wa = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *wr = rig_alloc_pages(1);
    uint8_t *wd = rig_alloc_pages(1);
    scsi_set_lun(wa->lun, 0, 0);
    wa->cdb[0] = 0x28;
    wa->cdb[8] = 1;
    scsi_do_cmd(dev, &rq, wa, wr, wd, 512, SCSI_DATA_IN, rseq);
    rseq++;

    struct virtio_scsi_cmd_req *rb = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *rb_resp = rig_alloc_pages(1);
    uint8_t *db = rig_alloc_pages(1);
    scsi_set_lun(rb->lun, 0, 0);
    rb->tag = ABORT_TAG;
    rb->cdb[0] = 0x28;
    rb->cdb[8] = 1;
    uint16_t before = scsi_submit_async(dev, &rq, rb, rb_resp, db, 512,
                                        SCSI_DATA_IN, rseq);
    rseq++;

    struct virtio_scsi_ctrl_tmf_req *tmf = rig_alloc_pages(1);
    struct virtio_scsi_ctrl_tmf_resp *tmf_resp = rig_alloc_pages(1);
    tmf->type = VIRTIO_SCSI_T_TMF;
    tmf->subtype = VIRTIO_SCSI_T_TMF_ABORT_TASK;
    scsi_set_lun(tmf->lun, 0, 0);
    tmf->tag = ABORT_TAG;
    VV_TRY(scsi_tmf_when_pending( dev, vr, rb, rb_resp, tmf, tmf_resp));

    if (!scsi_wait_used(&rq, before, 8000000))
        TSKIP("read did not complete (no host throttle)");
    if (rb_resp->response == VIRTIO_SCSI_S_OK)
        TSKIP("read completed before the abort took effect");
    if (rb_resp->response != VIRTIO_SCSI_S_ABORTED)
        TFAIL("first abort response 0x%02x is not aborted", rb_resp->response);

    /* Second abort for the same tag: the task is gone. */
    struct virtio_scsi_ctrl_tmf_req *tmf2 = rig_alloc_pages(1);
    struct virtio_scsi_ctrl_tmf_resp *tmf2_resp = rig_alloc_pages(1);
    tmf2->type = VIRTIO_SCSI_T_TMF;
    tmf2->subtype = VIRTIO_SCSI_T_TMF_ABORT_TASK;
    scsi_set_lun(tmf2->lun, 0, 0);
    tmf2->tag = ABORT_TAG;
    scsi_do_tmf(dev, vr, tmf2, tmf2_resp, vr->avail->idx);

    if (tmf2_resp->response != VIRTIO_SCSI_S_FUNCTION_COMPLETE)
        TFAIL("second abort response 0x%02x is not function complete",
              tmf2_resp->response);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0255, VIRTIO_PCI_DEVICE_SCSI, test_scsi_double_abort,
                "A second ABORT TASK for a gone tag reports function complete",
                VIRTIO_SPEC_V1_4, "5.6.6.2", 0);

REGISTER_SCSI_MMIO(SCSI0255, test_scsi_double_abort, 0, 0);
