/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RTC0024: RTC packed virtqueue read.
 *
 * Spec 2.8/5.23.6: Submit a READ_TIME request using the packed ring
 * format. Basic positive path for packed vring support. The device
 * must use the buffer with the ID of the last descriptor and write a
 * defined status. A device may have no clocks, so an error status
 * is valid.
 */
#include "virtio/virtio_test.h"

static test_result_t test_rtc_packed_read(struct virtio_dev *dev,
                                          struct vring_packed *vr)
{
    uint8_t *buf = rig_alloc_pages(1);

    struct rtc_req_read *req = (void *)buf;
    req->msg_type = VIRTIO_RTC_REQ_READ;
    req->clock_id = 0;

    struct rtc_resp_read *resp = (void *)(buf + 256);
    resp->status = 0xFF;

    /* Packed: request readable, response writable, two descriptors */
    vring_packed_set_desc(vr, 0, rig_virt_to_phys(req),
                          (uint32_t)sizeof(*req), 0,
                          VRING_PACKED_DESC_F_NEXT);
    vring_packed_set_desc(vr, 1, rig_virt_to_phys(resp),
                          (uint32_t)sizeof(*resp), 1,
                          VRING_PACKED_DESC_F_WRITE);
    __sync_synchronize();

    virtio_pci_kick(dev, vr->queue);
    VV_TRY(vv_wait_used_one_packed(vr, 0, 1, 1, NULL, VV_TIMEOUT_MS));
    __sync_synchronize();
    uint8_t status = resp->status;
    if (status != VIRTIO_RTC_S_OK && (status < VIRTIO_RTC_S_EOPNOTSUPP ||
                                      status > VIRTIO_RTC_S_EIO))
        TFAIL("READ_TIME response status %u is not defined", status);
    return TEST_PASS;
}

REGISTER_TEST_PACKED(RTC0024, VIRTIO_PCI_DEVICE_RTC, test_rtc_packed_read,
                     "RTC READ_TIME via packed virtqueue",
                     VIRTIO_SPEC_V1_4, "5.23.6");
