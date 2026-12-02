/* SPDX-License-Identifier: Apache-2.0 */
/* C0200: Verify console TX at the host on both sides of a pause. */
#include "virtio/host_sync.h"

static test_result_t transmit(struct virtio_dev *pci,
                               struct virtio_mmio_dev *mmio,
                               struct vring *ring, uint16_t *completed,
                               const char *message)
{
    uint16_t head = *completed % ring->size;
    size_t length = strlen(message);
    char *buffer = rig_alloc_pages(1);
    memcpy(buffer, message, length);
    __sync_synchronize();
    if (ring->used->idx != *completed || ring->avail->idx != *completed)
        TFAIL("unexpected console completion before submission");
    vv_desc(ring, head, buffer, length, 0, 0);
    vring_submit(ring, head);
    if (pci)
        virtio_pci_kick(pci, 1);
    else
        virtio_mmio_kick(mmio, 1);
    for (int elapsed = 0; elapsed < vv_host_timeout_ms(); elapsed++) {
        __sync_synchronize();
        if (ring->used->idx != *completed) {
            uint16_t expected = *completed + 1;
            if (ring->used->idx != expected ||
                ring->used->ring[*completed % ring->size].id != head)
                TFAIL("unexpected console TX completion or descriptor ID");
            *completed = expected;
            return TEST_PASS;
        }
        usleep(1000);
    }
    TFAIL("console TX did not complete");
}

static test_result_t pause_transmit(struct virtio_dev *pci,
                                     struct virtio_mmio_dev *mmio,
                                     struct vring *ring,
                                     struct vv_host_sync *sync)
{
    uint16_t completed = ring->used->idx;
    if (mmio) {
        puts("vv-mmio-ready");
        fflush(stdout);
    }
    VV_TRY(transmit(pci, mmio, ring, &completed, "vv-c0200-before\n"));
    puts("vv-c0200-before-pause");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-c0200-resumed", NULL, NULL));
    VV_TRY(transmit(pci, mmio, ring, &completed, "vv-c0200-after\n"));
    puts("vv-c0200-after-pause");
    fflush(stdout);
    return vv_host_sync_wait(sync, "vv-c0200-verified", NULL, NULL);
}

static test_result_t test_console_pause_tx(struct virtio_dev *dev,
                                           struct vring *ring)
{
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = pause_transmit(dev, NULL, ring, &sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

static test_result_t test_console_pause_mmio(struct virtio_mmio_dev *dev)
{
    if (virtio_mmio_init(dev) < 0)
        TFAIL("MMIO console feature negotiation failed");
    struct vring ring;
    VV_TRY(mmio_attach_queue(dev, &ring, 1));
    mmio_write32(dev, VIRTIO_MMIO_STATUS,
                 mmio_read32(dev, VIRTIO_MMIO_STATUS)
                 | VIRTIO_MMIO_STATUS_DRIVER_OK);
    struct vv_host_sync sync = {0};
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = pause_transmit(NULL, dev, &ring, &sync);
    test_result_t cleanup = vv_host_sync_close(&sync);
    return result == TEST_PASS ? cleanup : result;
}

REGISTER_TEST_Q(C0200, VIRTIO_PCI_DEVICE_CONSOLE, test_console_pause_tx,
                "Console peer verifies TX before and after pause",
                VIRTIO_SPEC_V1_2, "5.3", 1);

REGISTER_MMIO_VARIANT(C0200, 3, test_console_pause_mmio);
