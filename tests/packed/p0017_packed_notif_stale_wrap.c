/* SPDX-License-Identifier: Apache-2.0 */
/*
 * P0017: packed_notif_stale_wrap_counter
 *
 * Set the driver event suppression structure with a stale (inverted)
 * wrap counter. This confuses the device about when to send
 * notifications, testing the wrap counter comparison logic.
 */
#include "villain/virtio_test.h"

static test_result_t test_packed_notif_stale_wrap(struct virtio_dev *dev,
                                                  struct vring_packed *vr)
{
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);

    *status = 0xFF;

    /*
     * Set driver event to DESC mode with a stale wrap counter.
     * The off_wrap field encodes (off | (wrap << 15)).
     * Set wrap to the OPPOSITE of what the device expects.
     */
    volatile uint32_t *driver_event = (volatile uint32_t *)vr->driver_event;
    uint16_t stale_wrap = vr->wrap_counter ? 0 : 1;
    uint16_t off_wrap = (0) | (stale_wrap << 15);
    /* flags=DESC(2), off_wrap with inverted wrap counter */
    *driver_event = VRING_PACKED_EVENT_FLAG_DESC | ((uint32_t)off_wrap << 16);
    __sync_synchronize();

    /* Submit a normal request */
    vring_packed_set_desc(vr, 0, rig_virt_to_phys(hdr), sizeof(*hdr), 0,
                          VRING_PACKED_DESC_F_NEXT);
    vring_packed_set_desc(vr, 1, rig_virt_to_phys(data), 512, 1,
                          VRING_PACKED_DESC_F_NEXT | VRING_PACKED_DESC_F_WRITE);
    vring_packed_set_desc(vr, 2, rig_virt_to_phys(status), 1, 2,
                          VRING_PACKED_DESC_F_WRITE);

    return vv_kick_and_wait_packed(dev, vr, 0, 2, vr->wrap_counter, VV_TIMEOUT_MS);
}

REGISTER_TEST_PACKED(P0017, VIRTIO_PCI_DEVICE_BLK, test_packed_notif_stale_wrap,
                     "Notification suppression with stale wrap counter",
                     VIRTIO_SPEC_V1_2, "2.8.10");
