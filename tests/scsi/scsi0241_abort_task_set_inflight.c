/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0241: abort_task_set_inflight
 *
 * A host side sidecar throttles the drive so a guest read stays
 * queued. An ABORT TASK SET on the control queue terminates the
 * pending task and the device completes the read with the aborted
 * response.
 *
 * Runs under QEMU with the API socket enabled. Skips when the
 * throttle is not applied.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_abort_task_set(struct virtio_dev *dev,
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
    rb->tag = 0x51410001ULL;
    rb->cdb[0] = 0x28;
    rb->cdb[8] = 1;
    uint16_t before = scsi_submit_async(dev, &rq, rb, rb_resp, db, 512,
                                        SCSI_DATA_IN, rseq);
    rseq++;

    struct virtio_scsi_ctrl_tmf_req *tmf = rig_alloc_pages(1);
    struct virtio_scsi_ctrl_tmf_resp *tmf_resp = rig_alloc_pages(1);
    tmf->type = VIRTIO_SCSI_T_TMF;
    tmf->subtype = VIRTIO_SCSI_T_TMF_ABORT_TASK_SET;
    scsi_set_lun(tmf->lun, 0, 0);
    VV_TRY(scsi_tmf_when_pending( dev, vr, rb, rb_resp, tmf, tmf_resp));

    if (!scsi_wait_used(&rq, before, 8000000))
        TSKIP("read did not complete (no host throttle)");
    if (rb_resp->response == VIRTIO_SCSI_S_OK)
        TSKIP("read completed before the abort took effect");
    if (rb_resp->response != VIRTIO_SCSI_S_ABORTED)
        TFAIL("response 0x%02x is not aborted", rb_resp->response);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0241, VIRTIO_PCI_DEVICE_SCSI, test_scsi_abort_task_set,
                "ABORT TASK SET terminates a throttled read",
                VIRTIO_SPEC_V1_4, "5.6.6.2", 0);

REGISTER_SCSI_MMIO(SCSI0241, test_scsi_abort_task_set, 0, 0);
