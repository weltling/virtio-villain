/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0248: query_task_inflight
 *
 * A host side sidecar throttles the drive so a guest read stays
 * queued. A QUERY TASK on the control queue for that tag reports the
 * task as present. Skips when the throttle is not applied or the
 * device does not distinguish the query.
 */
#include "villain/scsi_util.h"

#define QUERY_TAG 0x48480001ULL

static test_result_t test_scsi_query_task(struct virtio_dev *dev,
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
    rb->tag = QUERY_TAG;
    rb->cdb[0] = 0x28;
    rb->cdb[8] = 1;
    scsi_submit_async(dev, &rq, rb, rb_resp, db, 512, SCSI_DATA_IN, rseq);
    rseq++;
    usleep(200000);

    struct virtio_scsi_ctrl_tmf_req *tmf = rig_alloc_pages(1);
    struct virtio_scsi_ctrl_tmf_resp *tmf_resp = rig_alloc_pages(1);
    tmf->type = VIRTIO_SCSI_T_TMF;
    tmf->subtype = VIRTIO_SCSI_T_TMF_QUERY_TASK;
    scsi_set_lun(tmf->lun, 0, 0);
    tmf->tag = QUERY_TAG;
    VV_TRY(scsi_tmf_when_pending( dev, vr, rb, rb_resp, tmf, tmf_resp));

    if (tmf_resp->response == VIRTIO_SCSI_S_FUNCTION_SUCCEEDED)
        return TEST_PASS;
    if (!scsi_tmf_response_valid(tmf_resp->response))
        TFAIL("query task response 0x%02x is undefined", tmf_resp->response);
    TSKIP("device does not report the queued task as present");
}

REGISTER_TEST_Q(SCSI0248, VIRTIO_PCI_DEVICE_SCSI, test_scsi_query_task,
                "QUERY TASK reports a throttled read as present",
                VIRTIO_SPEC_V1_4, "5.6.6.2", 0);

REGISTER_SCSI_MMIO(SCSI0248, test_scsi_query_task, 0, 0);
