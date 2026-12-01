/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RTC0011: RTC reserved bytes nonzero.
 *
 * Driver MUST set reserved fields in device-readable buffers to
 * zero. Send a CFG request with the reserved[6] bytes of the
 * header set to 0xAA. The device should still execute the
 * request safely.
 */
#include "villain/virtio_test.h"

static test_result_t test_rtc_reserved_nonzero(struct virtio_dev *dev,
                                               struct vring *vr)
{
    uint8_t *buf = rig_alloc_pages(1);
    struct rtc_req_head *req = (void *)buf;
    req->msg_type = VIRTIO_RTC_REQ_CFG;
    memset(req->reserved, 0xAA, sizeof(req->reserved));
    uint64_t base = rig_virt_to_phys(buf);

    vring_raw_set_desc(vr, 0, base, sizeof(*req),
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, base + 64, 16, VRING_DESC_F_WRITE, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(RTC0011, VIRTIO_PCI_DEVICE_RTC, test_rtc_reserved_nonzero,
              "RTC reserved bytes nonzero",
              VIRTIO_SPEC_V1_4, "5.23.6");
