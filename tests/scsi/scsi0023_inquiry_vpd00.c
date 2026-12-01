/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0023: inquiry_vpd_00
 *
 * INQUIRY with the EVPD bit for page 0x00 returns the supported vital
 * product data page list, whose page code field echoes 0x00.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_inquiry_vpd00(struct virtio_dev *dev,
                                             struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x12;      /* INQUIRY */
    req->cdb[1] = 0x01;      /* EVPD */
    req->cdb[2] = 0x00;      /* supported VPD pages */
    req->cdb[4] = 64;        /* allocation length */
    data[1] = 0xFF;

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, data, 64, SCSI_DATA_IN, 0));
    __sync_synchronize();
    if (resp->status != 0)
        TFAIL("status 0x%02x", resp->status);
    if (data[1] != 0x00)
        TFAIL("page code 0x%02x, expected 0x00", data[1]);
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0023, VIRTIO_PCI_DEVICE_SCSI, test_scsi_inquiry_vpd00,
                "INQUIRY VPD page 0x00 returns the supported page list",
                VIRTIO_SPEC_V1_2, "5.6.6.1", VV_QUEUE_LAST);
