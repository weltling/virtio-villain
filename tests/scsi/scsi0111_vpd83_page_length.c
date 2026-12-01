/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0111: vpd83_page_length
 *
 * The device identification VPD page 0x83 reports a nonzero page length
 * so it carries at least one designator.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_vpd83_len(struct virtio_dev *dev,
                                         struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x12;      /* INQUIRY */
    req->cdb[1] = 0x01;      /* EVPD */
    req->cdb[2] = 0x83;      /* device identification */
    req->cdb[4] = 128;

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, data, 128, SCSI_DATA_IN, 0));
    __sync_synchronize();
    if (resp->status != 0)
        TFAIL("status 0x%02x", resp->status);
    unsigned page_len = ((unsigned)data[2] << 8) | data[3];
    if (page_len == 0)
        TFAIL("page length is zero");
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0111, VIRTIO_PCI_DEVICE_SCSI, test_scsi_vpd83_len,
                "Device identification page carries a designator",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
