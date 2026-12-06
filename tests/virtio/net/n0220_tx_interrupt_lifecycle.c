/* SPDX-License-Identifier: Apache-2.0 */
/*
 * N0220: TX used buffer notifications keep arriving on their MSI-X
 * vector after a host pause and after an actual state restoration.
 * Spec 4.1.5.1.2.1 maps queue events to vectors and 2.7.7 notifies the
 * driver of used buffers unless it suppresses notifications.
 */
#include "virtio/msix_helpers.h"
#include "virtio/net_tx_helpers.h"

#define TX_QUEUE 1
#define MAX_QUEUES 16

struct net_irq {
    struct msix_test msix;
    struct vring queues[MAX_QUEUES];
    uint32_t number;
};

static test_result_t setup(struct net_irq *test)
{
    struct virtio_dev *dev = test->msix.dev;
    MSIX_CHECK(msix_open(&test->msix));
    if (virtio_pci_init_features(dev, 1ULL << VIRTIO_F_VERSION_1) < 0)
        TFAIL("device reset or feature negotiation failed");
    MSIX_CHECK(msix_enable_bus_master(&test->msix));
    uint16_t count = dev->common->num_queues;
    if (count > MAX_QUEUES)
        count = MAX_QUEUES;
    if (count <= TX_QUEUE)
        TSKIP("transmitq1 is unavailable");
    test->msix.queues = count;
    for (uint16_t q = 0; q < count; q++) {
        dev->common->queue_select = q;
        __sync_synchronize();
        uint16_t size = dev->common->queue_size;
        if (size < 2)
            TSKIP("queue %u cannot hold a TX chain", q);
        vring_alloc(&test->queues[q], size < 16 ? size : 16);
        vring_prepare(dev, &test->queues[q], q);
        if (q == TX_QUEUE)
            test->queues[q].avail->flags = 0;
        MSIX_CHECK(msix_queue_vector(&test->msix, q,
                                     q == TX_QUEUE ? 1 : VIRTIO_MSI_NO_VECTOR));
        dev->common->queue_enable = 1;
        __sync_synchronize();
    }
    MSIX_CHECK(msix_vector_mask(&test->msix, 1, 0));
    dev->common->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();
    if (!(dev->common->device_status & VIRTIO_STATUS_DRIVER_OK))
        TFAIL("device did not retain DRIVER_OK");
    return TEST_PASS;
}

static test_result_t notify(struct net_irq *test, const char *phase)
{
    struct virtio_dev *dev = test->msix.dev;
    struct vring *tx = &test->queues[TX_QUEUE];
    dev->common->queue_select = TX_QUEUE;
    __sync_synchronize();
    if (dev->common->queue_msix_vector != 1)
        TFAIL("%s: transmitq1 vector 0x%04x, expected 1", phase,
              dev->common->queue_msix_vector);
    uint64_t before[2];
    MSIX_CHECK(msix_counts(&test->msix, before));
    uint16_t heads[1];
    uint16_t previous = tx->used->idx;
    net_tx_offer(dev, tx, 0, test->number++, 1, 60, heads);
    VV_TRY(net_tx_complete(tx, previous, heads, 1));
    return msix_expect(&test->msix, before, 2);
}

static test_result_t check(struct net_irq *test, struct vv_host_sync *sync)
{
    VV_TRY(notify(test, "before pause"));
    puts("vv-n0220-pause-ready");
    fflush(stdout);
    VV_TRY(vv_host_sync_wait(sync, "vv-n0220-resumed", NULL, NULL));
    VV_TRY(notify(test, "after resume"));
    puts("vv-n0220-restore-ready");
    fflush(stdout);
    unsigned matched;
    VV_TRY(vv_host_sync_wait(sync, "vv-n0220-saved", "vv-n0220-restored",
                             &matched));
    if (matched == 0) {
        puts("vv-n0220-mutated");
        fflush(stdout);
        VV_TRY(vv_host_sync_wait(sync, "vv-n0220-restored", NULL, NULL));
        TFAIL("snapshot load did not restore guest execution state");
    }
    return notify(test, "after restore");
}

static test_result_t test(struct virtio_dev *dev)
{
    struct net_irq test = { .msix = { .dev = dev, .fd = -1 }, .number = 1 };
    struct vv_host_sync sync;
    test_result_t result = vv_host_sync_open(&sync);
    if (result == TEST_PASS)
        result = setup(&test);
    if (result == TEST_PASS)
        result = check(&test, &sync);
    result = msix_close(&test.msix, result);
    if (vv_host_sync_close(&sync) != TEST_PASS)
        result = TEST_FAIL;
    return result;
}

REGISTER_TEST_DEV_REQUIRES(N0220, VIRTIO_PCI_DEVICE_NET, test,
                           "TX interrupts survive pause and restore",
                           VIRTIO_SPEC_V1_2, "4.1.5.1.2.1",
                           1ULL << VIRTIO_F_VERSION_1, 2);
