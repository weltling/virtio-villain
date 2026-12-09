/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_MSIX_HELPERS_H
#define VV_MSIX_HELPERS_H

#include "virtio/virtio_test.h"
#include "rig/irq.h"

struct msix_test {
    struct virtio_dev *dev;
    struct rig_irq irq;
    struct vring queue[2];
    struct virtio_blk_outhdr *header[2];
    uint8_t *data[2];
    uint8_t *status[2];
    uint16_t completed[2];
    unsigned queues;
    unsigned __int128 features;
    int fd;
    int observing;
    uint8_t capability;
    volatile uint8_t *table;
    volatile uint8_t *pba;
};

/* Map MSI-X and open the IRQ observer for any virtio PCI device. */
test_result_t msix_open(struct msix_test *ctx);
/* Enable memory and bus mastering with both vectors masked. */
test_result_t msix_enable_bus_master(struct msix_test *ctx);
/* Reset the device and release what msix_open acquired. */
test_result_t msix_close(struct msix_test *ctx, test_result_t result);
test_result_t msix_run(struct virtio_dev *dev, unsigned queues,
                       test_result_t (*body)(struct msix_test *));
/* Same as msix_run with extra features that must be offered. */
test_result_t msix_run_features(struct virtio_dev *dev, unsigned queues,
                                unsigned __int128 features,
                                test_result_t (*body)(struct msix_test *));
test_result_t msix_activate(struct msix_test *ctx, uint16_t first,
                            uint16_t second);
test_result_t msix_queue_vector(struct msix_test *ctx, unsigned queue,
                                uint16_t vector);
test_result_t msix_config_vector(struct msix_test *ctx, uint16_t vector);
test_result_t msix_vector_mask(struct msix_test *ctx, unsigned vector, int masked);
test_result_t msix_function_mask(struct msix_test *ctx, int masked);
test_result_t msix_read(struct msix_test *ctx, unsigned queue);
test_result_t msix_counts(struct msix_test *ctx, uint64_t counts[2]);
test_result_t msix_expect(struct msix_test *ctx, const uint64_t before[2],
                          unsigned delivered);
test_result_t msix_settle(struct msix_test *ctx, const uint64_t before[2],
                          unsigned allowed);
test_result_t msix_pending(struct msix_test *ctx, unsigned expected);
/* REJECT if vector 0 or 1 fires within settle_ms after before. */
test_result_t msix_quiet(struct msix_test *ctx, const uint64_t before[2],
                         int settle_ms);
test_result_t msix_prepare_live(struct msix_test *ctx);
test_result_t msix_finish_live(struct msix_test *ctx);
test_result_t msix_wait_host(struct msix_test *ctx, const char *first,
                             const char *second, unsigned *matched);

#define MSIX_CHECK(expression) do { \
    test_result_t _result = (expression); \
    if (_result != TEST_PASS) \
        return _result; \
} while (0)

#endif
