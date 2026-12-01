/* SPDX-License-Identifier: Apache-2.0 */
/*
 * SCSI0108: inquiry_vendor_id
 *
 * The standard INQUIRY vendor identification field carries the QEMU
 * vendor string.
 */
#include "villain/scsi_util.h"

static test_result_t test_scsi_inq_vendor(struct virtio_dev *dev,
                                          struct vring *vr)
{
    struct virtio_scsi_cmd_req *req = rig_alloc_pages(1);
    struct virtio_scsi_cmd_resp *resp = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);

    scsi_set_lun(req->lun, 0, 0);
    req->cdb[0] = 0x12;      /* INQUIRY */
    req->cdb[4] = 96;

    VV_TRY(scsi_do_cmd(dev, vr, req, resp, data, 96, SCSI_DATA_IN, 0));
    __sync_synchronize();
    if (resp->status != 0)
        TFAIL("status 0x%02x", resp->status);
    if (memcmp(data + 8, "QEMU", 4) != 0)
        TFAIL("vendor id not QEMU");
    return TEST_PASS;
}

REGISTER_TEST_Q(SCSI0108, VIRTIO_PCI_DEVICE_SCSI, test_scsi_inq_vendor,
                "INQUIRY vendor identification is QEMU",
                VIRTIO_SPEC_V1_4, "5.6.6.1", VV_QUEUE_LAST);
