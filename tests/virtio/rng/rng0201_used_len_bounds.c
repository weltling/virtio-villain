/* SPDX-License-Identifier: Apache-2.0 */
/*
 * RNG0201: Used length and writes stay within the offered buffers.
 *
 * Spec 5.4.6.2: the device MUST place one or more random bytes into
 * the buffer. Spec 2.7.8.2: the device MUST write at least len bytes
 * from the first writable buffer. Offer a single buffer, then a chain
 * of three buffers, each followed by a guard. The used length must be
 * at least 1 and at most the offered capacity, and no guard byte may
 * change.
 */
#include "virtio/virtio_test.h"

#define RNG_SEGMENT 64
#define RNG_GUARD 64
#define RNG_FILL 0xa5

static test_result_t check_guards(uint8_t *const segments[], unsigned count)
{
    for (unsigned s = 0; s < count; s++)
        for (unsigned i = 0; i < RNG_GUARD; i++)
            if (segments[s][RNG_SEGMENT + i] != RNG_FILL)
                TFAIL("guard byte %u after buffer %u changed to 0x%02x",
                      i, s, segments[s][RNG_SEGMENT + i]);
    return TEST_PASS;
}

static test_result_t request(struct virtio_dev *dev, struct vring *vr,
                             uint8_t *const segments[], unsigned count)
{
    for (unsigned s = 0; s < count; s++) {
        memset(segments[s], RNG_FILL, RNG_SEGMENT + RNG_GUARD);
        uint16_t flags = VRING_DESC_F_WRITE;
        if (s + 1 < count)
            flags |= VRING_DESC_F_NEXT;
        vv_desc(vr, s, segments[s], RNG_SEGMENT, flags, s + 1);
    }
    uint16_t previous = vr->used->idx;
    __sync_synchronize();
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    uint32_t len;
    VV_TRY(vv_wait_used_one(vr, previous, 0, &len, VV_TIMEOUT_MS));
    __sync_synchronize();
    if (len == 0)
        TFAIL("used length 0 for %u writable bytes", count * RNG_SEGMENT);
    if (len > count * RNG_SEGMENT)
        TFAIL("used length %u exceeds %u writable bytes", len,
              count * RNG_SEGMENT);
    return check_guards(segments, count);
}

static test_result_t test_rng_used_len_bounds(struct virtio_dev *dev,
                                              struct vring *vr)
{
    uint8_t *segments[3];
    for (unsigned s = 0; s < 3; s++)
        segments[s] = rig_alloc_pages(1);
    VV_TRY(request(dev, vr, segments, 1));
    return request(dev, vr, segments, 3);
}

REGISTER_TEST(RNG0201, VIRTIO_PCI_DEVICE_RNG, test_rng_used_len_bounds,
              "Used length and writes stay within the offered buffers",
              VIRTIO_SPEC_V1_3, "5.4.6.2");
