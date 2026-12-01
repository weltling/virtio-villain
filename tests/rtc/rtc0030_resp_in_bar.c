/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RTC0030: RTC CFG response descriptor in device MMIO BAR.
 *
 * Spec 5.23.6: The RTC CFG request returns a writable
 * response. Submit a CFG whose writable response descriptor
 * addr points at the device's own common configuration BAR
 * rather than RAM. A device that writes the status and clock
 * count through the generic memory API without validating the
 * target region can wedge or corrupt its own registers. The
 * device must reject or handle the non RAM target cleanly.
 */
#include "villain/virtio_test.h"

static test_result_t test_rtc_resp_in_bar(struct virtio_dev *dev,
                                          struct vring *vr)
{
    uint8_t *buf = rig_alloc_pages(1);
    struct rtc_req_head *req = (void *)buf;
    req->msg_type = VIRTIO_RTC_REQ_CFG;

    uint64_t mmio_phys = dev->common_phys;

    vv_desc(vr, 0, buf, sizeof(*req), VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, mmio_phys, sizeof(struct rtc_resp_cfg),
                       VRING_DESC_F_WRITE, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST(RTC0030, VIRTIO_PCI_DEVICE_RTC, test_rtc_resp_in_bar,
              "RTC CFG response descriptor in device MMIO BAR",
              VIRTIO_SPEC_V1_4, "5.23.6");
