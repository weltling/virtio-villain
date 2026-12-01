/* SPDX-License-Identifier: Apache-2.0 */
/*
 * F0025: FUSE INIT on hiprio queue.
 *
 * Spec 5.11.5: The hiprio queue (queue 0) is for FORGET requests
 * only. Submitting a FUSE_INIT on it is a protocol violation.
 * The device must not crash or corrupt state.
 */
#include "villain/virtio_test.h"
#include "villain/fuse.h"

static test_result_t test_fs_init_on_hiprio(struct virtio_dev *dev,
                                            struct vring *vr)
{
    uint8_t *page = rig_alloc_pages(1);

    struct fuse_in_header *hdr = (struct fuse_in_header *)page;
    struct fuse_init_in *init = (struct fuse_init_in *)(page + sizeof(*hdr));

    hdr->len    = sizeof(*hdr) + sizeof(*init);
    hdr->opcode = FUSE_INIT;
    hdr->unique = 1;
    init->major = 7;
    init->minor = 31;
    init->max_readahead = 4096;

    uint64_t phys = rig_virt_to_phys(page);

    vring_raw_set_desc(vr, 0, phys, hdr->len, VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, phys + 256, 256, VRING_DESC_F_WRITE, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q(F0025, VIRTIO_PCI_DEVICE_FS, test_fs_init_on_hiprio,
                "FUSE INIT submitted on hiprio queue",
                VIRTIO_SPEC_V1_2, "5.11.5", 0);
