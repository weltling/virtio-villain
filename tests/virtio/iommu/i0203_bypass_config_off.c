/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0203: Clearing bypass stops DMA from unattached endpoints.
 *
 * With VIRTIO_IOMMU_F_BYPASS_CONFIG negotiated the driver MAY write 0
 * to bypass, and spec 5.13.4 says the device MUST NOT present a value
 * other than 0 or 1. Spec 5.13.6.2: the device SHOULD NOT let
 * unattached endpoints that are not in bypass mode access guest
 * memory. With bypass 0, set by the device or written by the driver,
 * let the unattached block device read into a guard page. A changed
 * guard page is REJECT. A bypass written by the driver is restored
 * because spec 5.13.4 keeps it across a device reset.
 */
#include "virtio/iommu_dma_helpers.h"

#define I0203_FILL 0x5a

static test_result_t read_sector(struct virtio_dev *dev, struct vring *ring,
                                 uint8_t *page, int *completed)
{
    struct virtio_blk_outhdr *header = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *status = rig_alloc_pages(1);
    *status = 0xff;
    vv_desc(ring, 0, header, sizeof(*header), VRING_DESC_F_NEXT, 1);
    vv_desc(ring, 1, page, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(ring, 2, status, 1, VRING_DESC_F_WRITE, 0);
    uint16_t previous = ring->used->idx;
    __sync_synchronize();
    vring_submit(ring, 0);
    virtio_pci_kick(dev, ring->queue);
    *completed = 0;
    for (int i = 0; i < VV_TIMEOUT_MS && !*completed; i++) {
        __sync_synchronize();
        if (ring->used->idx != previous)
            *completed = *status == VIRTIO_BLK_S_OK ? 1 : -1;
        else
            usleep(1000);
    }
    return TEST_PASS;
}

/* REJECT when the unattached device writes a guard page with bypass 0. */
static test_result_t probe(struct virtio_dev *dev, struct vring *ring)
{
    uint8_t *guard = rig_alloc_pages(1);
    memset(guard, I0203_FILL, PAGE_SIZE);
    int completed;
    VV_TRY(read_sector(dev, ring, guard, &completed));
    for (unsigned i = 0; i < PAGE_SIZE; i++)
        if (guard[i] != I0203_FILL)
            TREJECT("unattached endpoint wrote guest memory with bypass 0");
    return TEST_PASS;
}

static test_result_t check(struct iommu_dma *ctx, struct virtio_dev *dev,
                           struct vring *ring)
{
    if (!virtio_pci_feature_offered(&ctx->iommu, VIRTIO_IOMMU_F_BYPASS_CONFIG))
        TSKIP("virtio-iommu does not offer BYPASS_CONFIG");
    volatile struct virtio_iommu_config *config = ctx->iommu.device_cfg;
    uint8_t bypass = config->bypass;
    if (bypass > 1)
        TFAIL("bypass reads %u", bypass);
    if (bypass == 0)
        return probe(dev, ring);

    config->bypass = 0;
    __sync_synchronize();
    bypass = config->bypass;
    if (bypass > 1)
        TFAIL("bypass reads %u", bypass);
    test_result_t verdict = bypass == 0 ? probe(dev, ring) : TEST_PASS;
    if (bypass != 0) {
        printf("vv-reject bypass stayed 1 after the driver wrote 0\n");
        verdict = TEST_REJECT;
    }
    config->bypass = 1;
    __sync_synchronize();
    if (config->bypass != 1)
        TFAIL("bypass did not return to 1");
    return verdict;
}

static test_result_t test_bypass_config_off(struct virtio_dev *dev,
                                            struct vring *ring)
{
    struct iommu_dma ctx;
    test_result_t result = iommu_dma_open(&ctx, dev);
    if (result == TEST_PASS)
        result = check(&ctx, dev, ring);
    return iommu_dma_close(&ctx, result);
}

REGISTER_TEST(I0203, VIRTIO_PCI_DEVICE_BLK, test_bypass_config_off,
              "Clearing bypass stops DMA from unattached endpoints",
              VIRTIO_SPEC_V1_3, "5.13.6.2");
