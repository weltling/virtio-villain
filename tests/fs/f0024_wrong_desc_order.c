/* SPDX-License-Identifier: Apache-2.0 */
/*
 * F0024: FUSE request with wrong descriptor order.
 *
 * Spec 5.11.6: Submit a FUSE request where the writable response
 * descriptor appears before the readable request descriptor in the
 * chain. The device must reject or handle the malformed chain
 * gracefully.
 */
#include "villain/virtio_test.h"
#include "villain/fuse.h"

static test_result_t test_fs_wrong_desc_order(struct virtio_dev *dev,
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

    /* Wrong order: writable first, then readable */
    vring_raw_set_desc(vr, 0, phys + 256, 256,
                       VRING_DESC_F_WRITE | VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, phys, hdr->len, 0, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q(F0024, VIRTIO_PCI_DEVICE_FS, test_fs_wrong_desc_order,
                "FUSE request with writable before readable descriptor",
                VIRTIO_SPEC_V1_2, "5.11.6", 1);
