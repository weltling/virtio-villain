/* SPDX-License-Identifier: Apache-2.0 */
#include "villain/pci_hotplug.h"
#include "villain/virtio_iommu.h"

static test_result_t test_vdpa_bypass(struct virtio_dev *iommu, struct vring *rq)
{
    struct virtio_dev blk = {0};
    char hot_disk[512] = {0};

    /* The sidecar adds the only block device, so any block function is it. */
    puts("vv-vdpa-ready");
    for (int i = 0; i < 100; i++) {
        if (trigger_pci_rescan() == 0 &&
            find_other_dev(VIRTIO_PCI_DEVICE_BLK, NULL,
                           hot_disk, sizeof(hot_disk)) == 0)
            break;
        usleep(100000);
    }
    if (!hot_disk[0])
        return TEST_SKIP;

    unsigned segment, bus, slot, function;
    if (sscanf(bdf_of(hot_disk), "%x:%x:%x.%x",
               &segment, &bus, &slot, &function) != 4)
        TFAIL("unexpected PCI address %s", bdf_of(hot_disk));
    uint32_t endpoint = segment << 16 | bus << 8 | slot << 3 | function;

    struct virtio_iommu_req_attach *attach = rig_alloc_pages(1);
    *attach = (struct virtio_iommu_req_attach){
        .head.type = VIRTIO_IOMMU_T_ATTACH,
        .domain = 1,
        .endpoint = endpoint,
        .flags = VIRTIO_IOMMU_ATTACH_F_BYPASS,
        .tail.status = 0xff,
    };
    vv_desc(rq, 0, attach, offsetof(struct virtio_iommu_req_attach, tail),
            VRING_DESC_F_NEXT, 1);
    vv_desc(rq, 1, &attach->tail, sizeof(attach->tail), VRING_DESC_F_WRITE, 0);
    if (vv_submit_and_wait(iommu, rq, 0) != TEST_PASS)
        TFAIL("IOMMU bypass ATTACH did not complete");
    if (attach->tail.status != VIRTIO_IOMMU_S_OK)
        TFAIL("IOMMU bypass ATTACH status %#x", attach->tail.status);

    if (strlen(hot_disk) >= sizeof(blk.slot))
        TFAIL("vDPA PCI path is too long");
    strcpy(blk.slot, hot_disk);
    if (virtio_pci_attach(VIRTIO_PCI_DEVICE_BLK, &blk) < 0)
        TFAIL("vDPA PCI initialization failed");
    if (!virtio_pci_feature_offered(&blk, VIRTIO_F_ACCESS_PLATFORM))
        TFAIL("vDPA disk did not offer ACCESS_PLATFORM");
    if (virtio_pci_init_features(&blk, VV_FEATURE_BIT(VIRTIO_F_ACCESS_PLATFORM)) < 0)
        TFAIL("vDPA feature negotiation failed");

    struct vring q;
    if (vring_alloc(&q, 16) < 0)
        TFAIL("vDPA queue allocation failed");
    vring_attach(&blk, &q, 0);
    blk.common->device_status |= VIRTIO_STATUS_DRIVER_OK;

    /* No MAP request is sent. The queue and buffers use guest physical addresses. */
    struct virtio_blk_outhdr *hdr = blk_hdr(VIRTIO_BLK_T_IN, 0);
    uint8_t *data = rig_alloc_pages(1);
    uint8_t *status = rig_alloc_pages(1);
    *status = 0xff;
    vv_desc(&q, 0, hdr, sizeof(*hdr), VRING_DESC_F_NEXT, 1);
    vv_desc(&q, 1, data, 512, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 2);
    vv_desc(&q, 2, status, 1, VRING_DESC_F_WRITE, 0);
    if (vv_submit_and_wait(&blk, &q, 0) != TEST_PASS)
        TFAIL("vDPA read did not complete in bypass mode");
    if (*status != VIRTIO_BLK_S_OK || q.used->ring[0].len != 513)
        TFAIL("vDPA read status %#x, used length %u",
              *status, q.used->ring[0].len);

    return TEST_PASS;
}

REGISTER_TEST_REQUIRES(I0201, VIRTIO_PCI_DEVICE_IOMMU, test_vdpa_bypass,
                       "Hot added vDPA disk DMA in an IOMMU bypass domain",
                       VIRTIO_SPEC_V1_2, "5.13.5.1",
                       VV_FEATURE_BIT(VIRTIO_IOMMU_F_BYPASS_CONFIG), 1);
