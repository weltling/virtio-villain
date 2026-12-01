/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0141: read6_nonzero_lba
 *
 * READ(6) of one block at a nonzero LBA returns a good status once the
 * power-on UNIT ATTENTION is cleared.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_read6_lba(struct virtio_dev *dev,
                                         struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    uint16_t seq = scsi_clear_ua(dev, vr, 0);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x08;      /* READ(6) */
    req->cdb[2] = 0x01;      /* LBA 500 */
    req->cdb[3] = 0xF4;
    req->cdb[4] = 1;         /* one block */

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, data, 512, SCSI_DATA_IN, seq));
    __sync_synchronize();
    if (resp->status != 0)
        TFAIL("status 0x%02x", resp->status);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0141, VIRTIO_PCI_DEVICE_SCSI, test_scsi_read6_lba,
                "READ(6) at a nonzero LBA returns good status",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
