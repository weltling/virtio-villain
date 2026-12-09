/* SPDX-License-Identifier: Apache-2.0 */
/*
 * C0203: Bytes written to the host console reach the guest unchanged.
 *
 * Spec 5.3.6: the device places incoming characters in receiveq
 * buffers and spec 2.7.8.2 makes len the number of bytes written.
 * Post four receive buffers, let the host write a marker into the
 * console socket and require the exact bytes in order.
 */
#include "virtio/virtio_test.h"
#include "virtio/host_sync.h"

#define C0203_MESSAGE "vv-c0203-host-input\n"
#define C0203_BUFFERS 4

static test_result_t test_console_rx_input(struct virtio_dev *dev,
                                           struct vring *ring)
{
    uint8_t *buffers[C0203_BUFFERS];
    for (unsigned i = 0; i < C0203_BUFFERS; i++) {
        buffers[i] = rig_alloc_pages(1);
        vv_desc(ring, i, buffers[i], 64, VRING_DESC_F_WRITE, 0);
        vring_submit(ring, i);
    }
    virtio_pci_kick(dev, ring->queue);
    puts("vv-c0203-ready");
    fflush(stdout);

    const size_t expected = strlen(C0203_MESSAGE);
    char received[C0203_BUFFERS * 64];
    size_t total = 0;
    uint16_t seen = 0;
    for (int elapsed = 0; elapsed < 10 * vv_host_timeout_ms() &&
                          total < expected; elapsed++) {
        __sync_synchronize();
        while (seen != ring->used->idx) {
            struct vring_used_elem element =
                ring->used->ring[seen % ring->size];
            if (element.id >= C0203_BUFFERS || element.len > 64)
                TFAIL("console RX completion ID %u length %u", element.id,
                      element.len);
            if (total + element.len > sizeof(received))
                TFAIL("console RX delivered more than the posted buffers");
            memcpy(received + total, buffers[element.id], element.len);
            total += element.len;
            seen++;
        }
        usleep(1000);
    }
    if (total != expected || memcmp(received, C0203_MESSAGE, expected))
        TFAIL("console RX received %zu bytes \"%.*s\", expected \"%s\"",
              total, (int)total, received, C0203_MESSAGE);
    return TEST_PASS;
}

REGISTER_TEST_Q(C0203, VIRTIO_PCI_DEVICE_CONSOLE, test_console_rx_input,
                "Host console input reaches the guest unchanged",
                VIRTIO_SPEC_V1_3, "5.3.6", 0);
