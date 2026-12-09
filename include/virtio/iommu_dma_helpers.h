/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VV_IOMMU_DMA_HELPERS_H
#define VV_IOMMU_DMA_HELPERS_H

#include "virtio/virtio_test.h"
#include "virtio/virtio_iommu.h"
#include "rig/pci.h"

/*
 * Program virtio-iommu from the guest harness so that block DMA goes
 * through a domain with chosen mappings. The IOMMU request queue itself
 * uses guest physical addresses.
 */
#define IOMMU_DMA_DOMAIN 1

struct iommu_dma {
    struct virtio_dev iommu;
    struct vring queue;
    struct vring events;
    uint32_t endpoint;
    int open;
    int attached;
};

static inline test_result_t iommu_dma_request(struct iommu_dma *ctx, void *req,
                                              uint32_t length, uint8_t *status)
{
    struct vring *ring = &ctx->queue;
    uint32_t head_length = length - sizeof(struct virtio_iommu_req_tail);
    uint64_t phys = rig_virt_to_phys(req);
    vring_raw_set_desc(ring, 0, phys, head_length, VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(ring, 1, phys + head_length,
                       sizeof(struct virtio_iommu_req_tail), VRING_DESC_F_WRITE, 0);
    struct virtio_iommu_req_tail *tail = (void *)((uint8_t *)req + head_length);
    tail->status = 0xff;
    uint16_t previous = ring->used->idx;
    __sync_synchronize();
    vring_submit(ring, 0);
    virtio_pci_kick(&ctx->iommu, ring->queue);
    VV_TRY(vv_wait_used_one(ring, previous, 0, NULL, VV_TIMEOUT_MS));
    __sync_synchronize();
    *status = tail->status;
    return TEST_PASS;
}

/* Open virtio-iommu and derive the endpoint ID of dev from its BDF. */
static inline test_result_t iommu_dma_open(struct iommu_dma *ctx,
                                           struct virtio_dev *dev)
{
    memset(ctx, 0, sizeof(*ctx));
    if (!virtio_pci_feature_offered(dev, VIRTIO_F_ACCESS_PLATFORM))
        TSKIP("block device is not behind a platform IOMMU");
    unsigned domain, bus, slot, function;
    if (sscanf(pci_slot_bdf(dev->slot), "%x:%x:%x.%x", &domain, &bus, &slot,
               &function) != 4)
        TFAIL("cannot parse PCI address %s", dev->slot);
    ctx->endpoint = bus << 8 | slot << 3 | function;
    if (virtio_pci_find(VIRTIO_PCI_DEVICE_IOMMU, &ctx->iommu) < 0)
        TSKIP("no virtio-iommu device");
    if (!virtio_pci_feature_offered(&ctx->iommu, VIRTIO_IOMMU_F_MAP_UNMAP))
        TSKIP("virtio-iommu does not offer MAP_UNMAP");
    unsigned __int128 wanted = (1ULL << VIRTIO_IOMMU_F_MAP_UNMAP) |
                               (1ULL << VIRTIO_IOMMU_F_INPUT_RANGE) |
                               (1ULL << VIRTIO_IOMMU_F_DOMAIN_RANGE) |
                               (1ULL << VIRTIO_IOMMU_F_BYPASS_CONFIG);
    if (virtio_pci_init_features(&ctx->iommu, wanted) < 0)
        TFAIL("virtio-iommu feature negotiation failed");
    ctx->open = 1;
    vring_alloc(&ctx->queue, 4);
    vring_attach(&ctx->iommu, &ctx->queue, 0);
    /* Some devices activate only once every queue is enabled. */
    if (ctx->iommu.common->num_queues > 1) {
        vring_alloc(&ctx->events, 4);
        vring_attach(&ctx->iommu, &ctx->events, 1);
    }
    ctx->iommu.common->device_status |= VIRTIO_STATUS_DRIVER_OK;
    __sync_synchronize();
    return TEST_PASS;
}

static inline test_result_t iommu_dma_attach(struct iommu_dma *ctx)
{
    struct virtio_iommu_req_attach *req = rig_alloc_pages(1);
    req->head.type = VIRTIO_IOMMU_T_ATTACH;
    req->domain = IOMMU_DMA_DOMAIN;
    req->endpoint = ctx->endpoint;
    uint8_t status;
    VV_TRY(iommu_dma_request(ctx, req, sizeof(*req), &status));
    if (status != VIRTIO_IOMMU_S_OK)
        TSKIP("ATTACH of endpoint 0x%x returned status %u", ctx->endpoint,
              status);
    ctx->attached = 1;
    return TEST_PASS;
}

static inline test_result_t iommu_dma_map(struct iommu_dma *ctx, uint64_t iova,
                                          uint64_t phys, uint32_t flags)
{
    struct virtio_iommu_req_map *req = rig_alloc_pages(1);
    req->head.type = VIRTIO_IOMMU_T_MAP;
    req->domain = IOMMU_DMA_DOMAIN;
    req->virt_start = iova;
    req->virt_end = iova + PAGE_SIZE - 1;
    req->phys_start = phys;
    req->flags = flags;
    uint8_t status;
    VV_TRY(iommu_dma_request(ctx, req, sizeof(*req), &status));
    if (status != VIRTIO_IOMMU_S_OK)
        TFAIL("MAP of IOVA 0x%llx returned status %u",
              (unsigned long long)iova, status);
    return TEST_PASS;
}

static inline test_result_t iommu_dma_unmap(struct iommu_dma *ctx,
                                            uint64_t iova)
{
    struct virtio_iommu_req_unmap *req = rig_alloc_pages(1);
    req->head.type = VIRTIO_IOMMU_T_UNMAP;
    req->domain = IOMMU_DMA_DOMAIN;
    req->virt_start = iova;
    req->virt_end = iova + PAGE_SIZE - 1;
    uint8_t status;
    VV_TRY(iommu_dma_request(ctx, req, sizeof(*req), &status));
    if (status != VIRTIO_IOMMU_S_OK)
        TFAIL("UNMAP of IOVA 0x%llx returned status %u",
              (unsigned long long)iova, status);
    return TEST_PASS;
}

/* Identity map a page that holds ring or request memory. */
static inline test_result_t iommu_dma_identity(struct iommu_dma *ctx,
                                               void *page)
{
    uint64_t phys = rig_virt_to_phys(page) & ~(uint64_t)(PAGE_SIZE - 1);
    return iommu_dma_map(ctx, phys, phys,
                         VIRTIO_IOMMU_MAP_F_READ | VIRTIO_IOMMU_MAP_F_WRITE);
}

/* Reset virtio-iommu, which removes domains and mappings. */
static inline test_result_t iommu_dma_close(struct iommu_dma *ctx,
                                            test_result_t result)
{
    if (ctx->open) {
        virtio_pci_reset(&ctx->iommu);
        if (ctx->iommu.common->device_status != 0)
            return TEST_FAIL;
    }
    return result;
}

#endif
