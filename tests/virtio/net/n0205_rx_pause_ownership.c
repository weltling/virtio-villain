/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0205: reclaimed RX buffers stay owned by the driver across pause.
 * Spec 2.7.14 returns buffer ownership when a used entry is observed.
 */
#include "virtio/host_sync.h"

static test_result_t receive(struct vring *vr, uint16_t previous,
                             uint16_t head, uint8_t *buffer, uint8_t number)
{
    for (int i = 0; i < vv_host_timeout_ms(); i++) {
        __sync_synchronize();
        if (vr->used->idx != previous) {
            uint16_t expected = previous + 1;
            struct vring_used_elem used = vr->used->ring[previous % vr->size];
            if (vr->used->idx != expected || used.id != head)
                TFAIL("RX completion index %u ID %u, expected index %u ID %u",
                      vr->used->idx, used.id, expected, head);
            if (used.len != sizeof(struct virtio_net_hdr_mrg) + 64)
                TFAIL("RX completion length %u, expected 76", used.len);
            uint8_t tag[22];
            memcpy(tag, "vv-rx-", 6);
            memset(tag + 6, 0, 3);
            tag[9] = number;
            memset(tag + 10, 0x42, 12);
            if (memcmp(buffer + used.len - sizeof(tag), tag, sizeof(tag)))
                TFAIL("RX packet sequence did not match %u", number);
            return TEST_PASS;
        }
        usleep(1000);
    }
    TFAIL("RX packet %u did not complete", number);
}

static test_result_t reclaimed(const uint8_t *buffer)
{
    __sync_synchronize();
    for (unsigned i = 0; i < PAGE_SIZE; i++) {
        if (buffer[i] != 0xa5)
            TFAIL("reclaimed RX buffer changed at byte %u", i);
    }
    return TEST_PASS;
}

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct vv_host_sync *sync)
{
    if (vr->size < 2)
        TSKIP("RX ownership requires two descriptors");
    VV_TRY(vv_host_sync_wait(sync, "vv-net-rx-start", NULL, NULL));
    uint8_t *old_buffer = rig_alloc_pages(1);
    uint8_t *new_buffer = rig_alloc_pages(1);
    vv_desc(vr, 0, old_buffer, PAGE_SIZE, VRING_DESC_F_WRITE, 0);
    vring_submit(vr, 0);
    virtio_pci_kick(dev, vr->queue);
    puts("vv-net-rx-first-ready");
    fflush(stdout);
    VV_TRY(receive(vr, 0, 0, old_buffer, 1));
    memset(old_buffer, 0xa5, PAGE_SIZE);
    __sync_synchronize();
    puts("vv-net-rx-pause-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-net-rx-pause-done", NULL, NULL));
    VV_TRY(reclaimed(old_buffer));
    if (vr->used->idx != 1)
        TFAIL("idle RX index changed after pause to %u", vr->used->idx);

    vv_desc(vr, 1, new_buffer, PAGE_SIZE, VRING_DESC_F_WRITE, 0);
    vring_submit(vr, 1);
    virtio_pci_kick(dev, vr->queue);
    puts("vv-net-rx-second-ready");
    fflush(stdout);
    test_result_t result = receive(vr, 1, 1, new_buffer, 2);
    if (reclaimed(old_buffer) != TEST_PASS)
        return TEST_FAIL;
    return result;
}

static test_result_t test(struct virtio_dev *dev, struct vring *vr)
{
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = check(dev, vr, &sync);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_TEST_Q_REQUIRES(N0205, VIRTIO_PCI_DEVICE_NET, test,
                         "RX ownership survives host pause and resume",
                         VIRTIO_SPEC_V1_2, "2.7.14", 0,
                         1ULL << VIRTIO_F_VERSION_1, 2);
