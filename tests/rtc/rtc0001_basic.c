/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RTC0001: RTC basic CFG request.
 *
 * Submit a VIRTIO_RTC_REQ_CFG message: a readable header
 * descriptor chained to a writable response descriptor on the
 * requestq (queue 0). Per spec the device fills num_clocks and
 * sets status=OK.
 */
#include "villain/virtio_test.h"

static test_result_t test_rtc_basic(struct virtio_dev *dev,
                                    struct vring *vr)
{
    uint8_t *buf = rig_alloc_pages(1);
    struct rtc_req_head *req = (void *)buf;
    req->msg_type = VIRTIO_RTC_REQ_CFG;
    uint64_t base = rig_virt_to_phys(buf);

    vring_raw_set_desc(vr, 0, base, sizeof(*req),
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, base + 64, sizeof(struct rtc_resp_cfg),
                       VRING_DESC_F_WRITE, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(RTC0001, VIRTIO_PCI_DEVICE_RTC, test_rtc_basic,
              "RTC basic CFG request",
              VIRTIO_SPEC_V1_4, "5.23.6");
