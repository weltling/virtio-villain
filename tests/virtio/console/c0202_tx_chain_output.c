/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0202: A TX buffer chain reaches the host as one ordered byte stream.
 *
 * Spec 5.3.6: the driver places outgoing characters in a transmitq
 * buffer, and spec 2.7.4 makes the chained descriptors one buffer.
 * Transmit a marker split over three descriptors of different length
 * and let the host compare the captured console output.
 */
#include "virtio/host_sync.h"

static const char *const parts[] = { "vv-c0202-", "chain-of-three-", "x\n" };

static test_result_t transmit(struct virtio_dev *dev, struct vring *ring,
                              struct vv_host_sync *sync)
{
    uint16_t previous = ring->used->idx;
    for (unsigned i = 0; i < 3; i++) {
        char *buffer = rig_alloc_pages(1);
        memcpy(buffer, parts[i], strlen(parts[i]));
        vv_desc(ring, i, buffer, strlen(parts[i]),
                i < 2 ? VRING_DESC_F_NEXT : 0, i + 1);
    }
    __sync_synchronize();
    vring_submit(ring, 0);
    virtio_pci_kick(dev, ring->queue);
    VV_TRY(vv_wait_used_one(ring, previous, 0, NULL, vv_host_timeout_ms()));
    puts("vv-c0202-sent");
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, "vv-c0202-verified", "vv-c0202-mismatch",
                             &matched));
    if (matched)
        TFAIL("host console output differs from the transmitted chain");
    return TEST_PASS;
}

static test_result_t test_console_tx_chain(struct virtio_dev *dev,
                                           struct vring *ring)
{
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = transmit(dev, ring, &sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST_Q(C0202, VIRTIO_PCI_DEVICE_CONSOLE, test_console_tx_chain,
                "Console peer verifies a chained TX buffer",
                VIRTIO_SPEC_V1_3, "5.3.6", 1);
