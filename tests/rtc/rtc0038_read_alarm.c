/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RTC0038: READ_ALARM returns a deterministic response.
 *
 * Spec 5.23.6: with VIRTIO_RTC_F_ALARM negotiated the driver may
 * query the current alarm for a clock with a READ_ALARM request.
 * The device must return a status byte and leave a well formed
 * response. This test issues READ_ALARM for clock 0 and checks
 * that the device fills the response status field and stays
 * alive, without asserting a particular alarm value.
 */
#include "villain/virtio_test.h"

/* READ_ALARM request. Header followed by the clock id, matching
 * the layout used by the other clock selecting requests. */
struct rtc_req_read_alarm {
    uint16_t msg_type;
    uint8_t  reserved[6];
    uint16_t clock_id;
    uint8_t  reserved2[6];
} __attribute__((packed));

static test_result_t test_rtc_read_alarm(struct virtio_dev *dev,
                                         struct vring *vr)
{
    if (!virtio_pci_feature_offered(dev, VIRTIO_RTC_F_ALARM))
        return TEST_SKIP;

    struct rtc_req_read_alarm *req = rig_alloc_pages(1);
    uint8_t *resp = rig_alloc_pages(1);
    memset(resp, 0xFF, 64);
    req->msg_type = VIRTIO_RTC_REQ_READ_ALARM;
    req->clock_id = 0;

    vv_desc(vr, 0, req, sizeof(*req), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, resp, 64, VRING_DESC_F_WRITE, 0);
    VV_TRY(vv_submit_and_wait(dev, vr, 0));

    /* status byte is at offset 0 in every RTC response. A value of
     * ENODEV means the clock is absent, which is a valid answer. */
    if (resp[0] == VIRTIO_RTC_S_ENODEV)
        return TEST_SKIP;
    if (resp[0] == 0xFF)
        TFAIL("device left response status untouched");

    return TEST_PASS;
}

REGISTER_TEST_REQUIRES(RTC0038, VIRTIO_PCI_DEVICE_RTC, test_rtc_read_alarm,
              "READ_ALARM returns a deterministic response",
              VIRTIO_SPEC_V1_4, "5.23.6",
              (1ULL << VIRTIO_RTC_F_ALARM), 0);
