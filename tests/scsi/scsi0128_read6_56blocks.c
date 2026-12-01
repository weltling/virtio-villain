/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0128: read6_56blocks
 *
 * READ(6) of fifty six consecutive blocks, described one page per
 * descriptor, returns a good status once the power-on UNIT ATTENTION is
 * cleared.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_read6_56(struct virtio_dev *dev,
                                        struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(8);

    uint16_t seq = scsi_clear_ua(dev, vr, 0);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x08;      /* READ(6) */
    req->cdb[4] = 56;        /* transfer length in blocks */

    VV_TRY(scsi_do_cmd_paged(dev, vr, req, resp, data, 56 * 512,
                             SCSI_DATA_IN, seq));
    __sync_synchronize();
    if (resp->status != 0)
        TFAIL("status 0x%02x", resp->status);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0128, VIRTIO_PCI_DEVICE_SCSI, test_scsi_read6_56,
                "READ(6) of fifty six blocks returns good status",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
