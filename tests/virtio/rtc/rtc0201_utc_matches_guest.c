/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RTC0201: UTC-like clocks read the current time since 1970.
 *
 * RTC device draft, Control Requests: for any UTC-like clock the
 * device MUST use the UTC time standard and the epoch of January 1,
 * 1970, 00:00 UTC. Enumerate the clocks with CFG and CLOCK_CAP and
 * read each UTC-like clock. The reading must be within 60 seconds of
 * the guest CLOCK_REALTIME, which the guest set from the platform RTC
 * at boot. A failed READ of an existing clock is REJECT.
 */
#include "virtio/virtio_test.h"

#include <time.h>

#define RTC_TOLERANCE_NS (60ULL * 1000000000ULL)
#define RTC_TYPE_UTC 0
#define RTC_TYPE_UTC_SMEARED 3
#define RTC_TYPE_UTC_MAYBE_SMEARED 4

struct rtc_head_req { uint16_t msg_type; uint8_t reserved[6]; } __attribute__((packed));
struct rtc_head_resp { uint8_t status; uint8_t reserved[7]; } __attribute__((packed));
struct rtc_clock_req {
    struct rtc_head_req head;
    uint16_t clock_id;
    uint8_t reserved[6];
} __attribute__((packed));
struct rtc_cfg_resp {
    struct rtc_head_resp head;
    uint16_t num_clocks;
    uint8_t reserved[6];
} __attribute__((packed));
struct rtc_cap_resp {
    struct rtc_head_resp head;
    uint8_t type;
    uint8_t leap_second_smearing;
    uint8_t flags;
    uint8_t reserved[5];
} __attribute__((packed));
struct rtc_read_resp {
    struct rtc_head_resp head;
    uint64_t clock_reading;
} __attribute__((packed));

static test_result_t rtc_call(struct virtio_dev *dev, struct vring *vr,
                              void *req, uint32_t req_len,
                              void *resp, uint32_t resp_len)
{
    memset(resp, 0xff, resp_len);
    vv_desc(vr, 0, req, req_len, VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, resp, resp_len, VRING_DESC_F_WRITE, 0);
    uint16_t previous = vr->used->idx;
    __sync_synchronize();
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    VV_TRY(vv_wait_used_one(vr, previous, 0, NULL, VV_TIMEOUT_MS));
    __sync_synchronize();
    return TEST_PASS;
}

static test_result_t test_rtc_utc_matches_guest(struct virtio_dev *dev,
                                                struct vring *vr)
{
    struct rtc_clock_req *req = rig_alloc_pages(1);
    uint8_t *resp = rig_alloc_pages(1);
    struct timespec now;
    if (clock_gettime(CLOCK_REALTIME, &now) < 0 || now.tv_sec < 1577836800)
        TSKIP("guest CLOCK_REALTIME was not set from a platform RTC");

    memset(req, 0, sizeof(*req));
    req->head.msg_type = VIRTIO_RTC_REQ_CFG;
    VV_TRY(rtc_call(dev, vr, req, sizeof(req->head), resp,
                    sizeof(struct rtc_cfg_resp)));
    struct rtc_cfg_resp *cfg = (void *)resp;
    if (cfg->head.status != VIRTIO_RTC_S_OK)
        TFAIL("CFG status %u", cfg->head.status);
    uint16_t clocks = cfg->num_clocks;

    unsigned checked = 0;
    for (uint16_t id = 0; id < clocks; id++) {
        memset(req, 0, sizeof(*req));
        req->head.msg_type = VIRTIO_RTC_REQ_CLOCK_CAP;
        req->clock_id = id;
        VV_TRY(rtc_call(dev, vr, req, sizeof(*req), resp,
                        sizeof(struct rtc_cap_resp)));
        struct rtc_cap_resp *cap = (void *)resp;
        if (cap->head.status != VIRTIO_RTC_S_OK)
            TFAIL("CLOCK_CAP of clock %u below num_clocks %u has status %u",
                  id, clocks, cap->head.status);
        uint8_t type = cap->type;
        if (type != RTC_TYPE_UTC && type != RTC_TYPE_UTC_SMEARED &&
            type != RTC_TYPE_UTC_MAYBE_SMEARED)
            continue;

        memset(req, 0, sizeof(*req));
        req->head.msg_type = VIRTIO_RTC_REQ_READ;
        req->clock_id = id;
        VV_TRY(rtc_call(dev, vr, req, sizeof(*req), resp,
                        sizeof(struct rtc_read_resp)));
        struct rtc_read_resp *read = (void *)resp;
        if (read->head.status != VIRTIO_RTC_S_OK)
            TREJECT("READ of UTC-like clock %u has status %u", id,
                    read->head.status);
        if (clock_gettime(CLOCK_REALTIME, &now) < 0)
            TFAIL("read guest CLOCK_REALTIME: %s", strerror(errno));
        uint64_t guest = (uint64_t)now.tv_sec * 1000000000ULL + now.tv_nsec;
        uint64_t reading = read->clock_reading;
        uint64_t delta = reading > guest ? reading - guest : guest - reading;
        if (delta > RTC_TOLERANCE_NS)
            TFAIL("clock %u type %u reads %llu ns, guest time %llu ns",
                  id, type, (unsigned long long)reading,
                  (unsigned long long)guest);
        checked++;
    }
    if (!checked)
        TSKIP("device has no UTC-like clock");
    return TEST_PASS;
}

REGISTER_TEST(RTC0201, VIRTIO_PCI_DEVICE_RTC, test_rtc_utc_matches_guest,
              "UTC-like clocks read the current time since 1970",
              VIRTIO_SPEC_V1_4, "5.23.6");
