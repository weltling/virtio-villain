/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RTC0002: RTC CLOCK_CAP request.
 *
 * Probe capabilities of clock id 0. Spec: device fills type,
 * leap_second_smearing, flags, status=OK if the clock exists.
 */
#include "villain/virtio_test.h"

static test_result_t test_rtc_clock_cap(struct virtio_dev *dev,
                                        struct vring *vr)
{
    uint8_t *buf = rig_alloc_pages(1);
    struct rtc_req_clock_cap_legacy *req = (void *)buf;
    req->msg_type = VIRTIO_RTC_REQ_CLOCK_CAP;
    req->clock_id = 0;
    uint64_t base = rig_virt_to_phys(buf);

    vring_raw_set_desc(vr, 0, base, sizeof(*req),
                       VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, base + 64, sizeof(struct rtc_resp_clock_cap_legacy),
                       VRING_DESC_F_WRITE, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(RTC0002, VIRTIO_PCI_DEVICE_RTC, test_rtc_clock_cap,
              "RTC CLOCK_CAP request",
              VIRTIO_SPEC_V1_4, "5.23.6");
