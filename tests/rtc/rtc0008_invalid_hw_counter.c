/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RTC0008: RTC invalid hw_counter.
 *
 * VIRTIO_RTC_REQ_READ_CROSS with hw_counter=0x10 (neither
 * standard nor in 0xF0..0xFE experimental range). Per spec the
 * device sets status=VIRTIO_RTC_S_EOPNOTSUPP for unknown counter
 * ids.
 */
#include "villain/virtio_test.h"

static test_result_t test_rtc_invalid_hw(struct virtio_dev *dev,
                                         struct vring *vr)
{
    uint8_t *buf = rig_alloc_pages(1);
    struct rtc_req_read_cross *req = (void *)buf;
    req->msg_type = VIRTIO_RTC_REQ_READ_CROSS;
    req->hw_counter = 0x10;
    uint64_t base = rig_virt_to_phys(buf);

    vring_raw_set_desc(vr, 0, base, sizeof(*req),
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, base + 64, 24, VRING_DESC_F_WRITE, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(RTC0008, VIRTIO_PCI_DEVICE_RTC, test_rtc_invalid_hw,
              "RTC invalid hw_counter",
              VIRTIO_SPEC_V1_4, "5.23.6");
