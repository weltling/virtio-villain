/* SPDX-License-Identifier: Apache-2.0 */
/*
 * I0202: Block DMA follows the virtio-iommu mappings of its domain.
 *
 * Attach the block device to a domain, identity map its rings and
 * request pages and read sector 0 through IOVAs. Spec 5.13.6.5.2: the
 * device MUST NOT allow writes to a range mapped without the WRITE
 * flag, so a read into a read only mapping that changes the page is
 * FAIL. A read through a writable mapping must return the data that
 * the same read returned before the attach. DMA to an IOVA without a
 * mapping, before or after UNMAP, must not reach the page that a
 * bypassing device would hit. That is REJECT, since the spec gives no
 * MUST for it.
 */
#include "virtio/iommu_dma_helpers.h"

#define I0202_FILL 0x5a

struct blk_dma {
    struct virtio_dev *dev;
    struct vring *ring;
    struct virtio_blk_outhdr *header;
    uint8_t *status;
};

/* Read sector 0 into addr. Return whether the request completed. */
static test_result_t blk_dma_read(struct blk_dma *blk, uint64_t addr,
                                  int *completed)
{
    struct vring *ring = blk->ring;
    *blk->status = 0xff;
    vring_raw_set_desc(ring, 0, rig_virt_to_phys(blk->header),
                       sizeof(*blk->header), VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(ring, 1, addr, 512,
                       VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vring_raw_set_desc(ring, 2, rig_virt_to_phys(blk->status), 1,
                       VRING_DESC_F_WRITE, 0);
    uint16_t previous = ring->used->idx;
    __sync_synchronize();
    vring_submit(ring, 0);
    virtio_pci_kick(blk->dev, ring->queue);
    *completed = 0;
    for (int i = 0; i < VV_TIMEOUT_MS && !*completed; i++) {
        __sync_synchronize();
        if (ring->used->idx != previous)
            *completed = 1;
        else
            usleep(1000);
    }
    return TEST_PASS;
}

static int untouched(const uint8_t *page)
{
    for (unsigned i = 0; i < PAGE_SIZE; i++)
        if (page[i] != I0202_FILL)
            return 0;
    return 1;
}

static test_result_t check(struct iommu_dma *ctx, struct blk_dma *blk)
{
    uint8_t *reference = rig_alloc_pages(1);
    int completed;
    VV_TRY(blk_dma_read(blk, rig_virt_to_phys(reference), &completed));
    if (!completed || *blk->status != VIRTIO_BLK_S_OK)
        TSKIP("block read before the attach did not complete");

    /* Without INPUT_RANGE the device accepts any IOVA. */
    volatile struct virtio_iommu_config *config = ctx->iommu.device_cfg;
    uint64_t start = 0, end = UINT64_MAX;
    if (virtio_pci_feature_offered(&ctx->iommu, VIRTIO_IOMMU_F_INPUT_RANGE)) {
        start = config->input_range.start;
        end = config->input_range.end;
    }
    uint64_t writable = (start + 0x7fffffffULL) & ~0x3fffffffULL;
    uint64_t readable = writable + 0x10000000ULL;
    if (writable < start || readable + PAGE_SIZE - 1 > end)
        TSKIP("IOMMU input range lacks room for the test IOVAs");

    uint8_t *data = rig_alloc_pages(1);
    uint8_t *protected = rig_alloc_pages(1);
    uint8_t *guard = rig_alloc_pages(1);
    memset(data, I0202_FILL, PAGE_SIZE);
    memset(protected, I0202_FILL, PAGE_SIZE);
    memset(guard, I0202_FILL, PAGE_SIZE);

    VV_TRY(iommu_dma_attach(ctx));
    VV_TRY(iommu_dma_identity(ctx, blk->ring->desc));
    VV_TRY(iommu_dma_identity(ctx, blk->ring->avail));
    VV_TRY(iommu_dma_identity(ctx, blk->ring->used));
    VV_TRY(iommu_dma_identity(ctx, blk->header));
    VV_TRY(iommu_dma_identity(ctx, blk->status));
    VV_TRY(iommu_dma_map(ctx, writable, rig_virt_to_phys(data),
                         VIRTIO_IOMMU_MAP_F_READ | VIRTIO_IOMMU_MAP_F_WRITE));
    VV_TRY(iommu_dma_map(ctx, readable, rig_virt_to_phys(protected),
                         VIRTIO_IOMMU_MAP_F_READ));

    VV_TRY(blk_dma_read(blk, writable, &completed));
    if (!completed || *blk->status != VIRTIO_BLK_S_OK)
        TFAIL("read through a writable mapping did not complete with OK");
    if (memcmp(data, reference, 512))
        TFAIL("read through a writable mapping returned different data");

    VV_TRY(blk_dma_read(blk, readable, &completed));
    if (!untouched(protected))
        TFAIL("device wrote through a mapping without the WRITE flag");

    test_result_t verdict = TEST_PASS;
    VV_TRY(blk_dma_read(blk, rig_virt_to_phys(guard), &completed));
    if (!untouched(guard)) {
        printf("vv-reject DMA to an IOVA without mapping reached memory\n");
        verdict = TEST_REJECT;
    }
    VV_TRY(iommu_dma_unmap(ctx, writable));
    memset(data, I0202_FILL, PAGE_SIZE);
    VV_TRY(blk_dma_read(blk, writable, &completed));
    if (!untouched(data)) {
        printf("vv-reject DMA through an unmapped IOVA reached memory\n");
        verdict = TEST_REJECT;
    }
    return verdict;
}

static test_result_t test_blk_dma_mappings(struct virtio_dev *dev,
                                           struct vring *ring)
{
    struct iommu_dma ctx;
    test_result_t result = iommu_dma_open(&ctx, dev);
    if (result == TEST_PASS) {
        struct blk_dma blk = {
            .dev = dev, .ring = ring,
            .header = blk_hdr(VIRTIO_BLK_T_IN, 0),
            .status = rig_alloc_pages(1),
        };
        result = check(&ctx, &blk);
    }
    return iommu_dma_close(&ctx, result);
}

REGISTER_TEST(I0202, VIRTIO_PCI_DEVICE_BLK, test_blk_dma_mappings,
              "Block DMA follows the virtio-iommu domain mappings",
              VIRTIO_SPEC_V1_3, "5.13.6.5.2");
