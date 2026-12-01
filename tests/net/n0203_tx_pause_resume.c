/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0203: split TX queue progress survives host pause and resume.
 *
 * Spec 2.7.8: the used index advances once per completed buffer.
 * Change consumed available slots without publishing a new index.
 * Replay then changes completion IDs even if the used index catches up.
 * A block read acknowledges the host action independently of net RX.
 */
#include "villain/virtio_test.h"

#include <errno.h>
#include <time.h>

static int timeout_ms(void)
{
    return VV_TIMEOUT_MS * (vv_wait_scale > 0 ? vv_wait_scale : 1);
}

static test_result_t transmit(struct virtio_dev *dev, struct vring *vr,
                              uint16_t head, uint16_t previous)
{
    vring_submit(vr, head);
    virtio_pci_kick(dev, vr->queue);
    for (int i = 0; i < timeout_ms(); i++) {
        __sync_synchronize();
        uint16_t actual = vr->used->idx;
        if (actual != previous) {
            uint16_t expected = previous + 1;
            if (actual != expected)
                TFAIL("TX used index %u, expected %u", actual, expected);
            uint32_t id = vr->used->ring[previous % vr->size].id;
            if (id != head)
                TFAIL("TX completion ID %u, expected %u", id, head);
            return TEST_PASS;
        }
        usleep(1000);
    }
    TFAIL("TX did not complete after used index %u", previous);
}

static test_result_t wait_host(struct virtio_dev *block, struct vring *ring)
{
    const char token[] = "vv-net-pause-done";
    struct virtio_blk_outhdr *header = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);
    vv_desc(ring, 0, header, sizeof(*header), VRING_DESC_F_NEXT, 1);
    vv_desc(ring, 1, data, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(ring, 2, status, 1, VRING_DESC_F_WRITE, 0);

    struct timespec start, now;
    if (clock_gettime(CLOCK_MONOTONIC, &start) < 0)
        TFAIL("read host synchronization clock: %s", strerror(errno));
    uint64_t deadline = (uint64_t)start.tv_sec * 1000 + start.tv_nsec / 1000000
                        + 10u * timeout_ms();
    for (;;) {
        *status = 0xff;
        uint16_t before = ring->used->idx;
        vring_submit(ring, 0);
        virtio_pci_kick(block, ring->queue);
        int i;
        for (i = 0; i < timeout_ms(); i++) {
            __sync_synchronize();
            if (ring->used->idx != before)
                break;
            usleep(1000);
        }
        if (i == timeout_ms())
            TFAIL("host acknowledgement block read did not complete");
        if (ring->used->idx != (uint16_t)(before + 1) ||
            ring->used->ring[before % ring->size].id != 0)
            TFAIL("unexpected host acknowledgement block completion");
        if (*status != VIRTIO_BLK_S_OK)
            TFAIL("host acknowledgement block status %u", *status);
        if (!memcmp(data, token, sizeof(token)))
            return TEST_PASS;
        if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
            TFAIL("read host synchronization clock: %s", strerror(errno));
        if ((uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000 >= deadline)
            TSKIP("host pause acknowledgement unavailable");
        usleep(1000);
    }
}

static test_result_t check(struct virtio_dev *dev, struct vring *vr,
                           struct virtio_dev *block)
{
    block->common->queue_select = 0;
    __sync_synchronize();
    uint16_t maximum = block->common->queue_size;
    if (maximum < 4)
        TSKIP("host acknowledgement requires a block queue of size 4");
    struct vring sync_ring;
    vring_alloc(&sync_ring, maximum < 8 ? 4 : 8);
    vring_attach(block, &sync_ring, 0);
    block->common->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();

    for (uint16_t head = 0; head < 2; head++) {
        /* Modern net headers include num_buffers without MRG_RXBUF. */
        struct virtio_net_hdr_mrg *header = rig_alloc_pages(1);
        uint8_t *frame = (uint8_t *)(header + 1);
        memset(frame, 0xff, 6);
        memset(frame + 6, 0x02, 6);
        frame[12] = 0x88;
        frame[13] = 0xb5;
        memset(frame + 14, head + 1, 46);
        vv_desc(vr, head, header, sizeof(*header) + 60, 0, 0);
    }

    uint16_t completed = 0;
    for (unsigned i = 0; i <= vr->size; i++) {
        VV_TRY(transmit(dev, vr, 0, completed));
        completed++;
    }
    /* Consumed slots belong to the driver until published again via idx. */
    for (uint16_t i = 0; i < vr->size; i++)
        vring_raw_set_avail(vr, i, 1);
    __sync_synchronize();
    printf("vv-net-pause-ready used=%u\n", completed);
    fflush(stdout);
    VV_TRY(wait_host(block, &sync_ring));

    __sync_synchronize();
    if (vr->used->idx != completed)
        TFAIL("idle TX used index %u after resume, expected %u",
              vr->used->idx, completed);
    for (uint16_t i = 0; i < vr->size; i++) {
        if (vr->used->ring[i].id != 0)
            TFAIL("TX replay after resume at used slot %u: ID %u, expected 0",
                  i, vr->used->ring[i].id);
    }
    if (!(dev->common->device_status & VIRTIO_STATUS_DRIVER_OK) ||
        (dev->common->device_status &
         (VIRTIO_STATUS_FAILED | VIRTIO_STATUS_NEEDS_RESET)))
        TFAIL("net device status 0x%02x after resume",
              dev->common->device_status);
    VV_TRY(transmit(dev, vr, 1, completed));
    for (uint16_t i = 0; i < vr->size; i++) {
        uint32_t expected = i == completed % vr->size ? 1 : 0;
        if (vr->used->ring[i].id != expected)
            TFAIL("TX used slot %u changed: ID %u, expected %u",
                  i, vr->used->ring[i].id, expected);
    }
    return TEST_PASS;
}

static test_result_t test_net_tx_pause_resume(struct virtio_dev *dev,
                                             struct vring *vr)
{
    if (vr->size < 2)
        TSKIP("TX queue requires two descriptors");
    struct virtio_dev block;
    if (virtio_pci_find(VIRTIO_PCI_DEVICE_BLK, &block) < 0)
        TSKIP("host acknowledgement requires a virtio-blk device");
    if (virtio_pci_init(&block) < 0) {
        virtio_pci_reset(&block);
        TFAIL("host acknowledgement block feature negotiation failed");
    }
    test_result_t result = check(dev, vr, &block);
    virtio_pci_reset(&block);
    if (block.common->device_status != 0)
        TFAIL("host acknowledgement block reset did not complete");
    return result;
}

REGISTER_TEST_REQUIRES(N0203, VIRTIO_PCI_DEVICE_NET, test_net_tx_pause_resume,
                       "split TX queue progress survives host pause and resume",
                       VIRTIO_SPEC_V1_2, "2.7.8",
                       1ULL << VIRTIO_F_VERSION_1, 2);
