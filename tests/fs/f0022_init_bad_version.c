/* SPDX-License-Identifier: Apache-2.0 */
/*
 * F0022: FUSE INIT with mismatched protocol version.
 *
 * Spec 5.11.6: Submit a FUSE_INIT with major=9999 (far beyond the
 * supported protocol). The daemon must reject or negotiate down
 * rather than crashing.
 */
#include "villain/virtio_test.h"
#include "villain/fuse.h"

static test_result_t test_fs_init_bad_version(struct virtio_dev *dev,
                                              struct vring *vr)
{
    uint8_t *page = rig_alloc_pages(1);

    struct fuse_in_header *hdr = (struct fuse_in_header *)page;
    struct fuse_init_in *init = (struct fuse_init_in *)(page + sizeof(*hdr));

    hdr->len    = sizeof(*hdr) + sizeof(*init);
    hdr->opcode = FUSE_INIT;
    hdr->unique = 1;
    init->major = 9999;
    init->minor = 0;
    init->max_readahead = 4096;

    uint64_t phys = rig_virt_to_phys(page);

    vring_raw_set_desc(vr, 0, phys, hdr->len, VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, phys + 256, 256, VRING_DESC_F_WRITE, 0);
    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q(F0022, VIRTIO_PCI_DEVICE_FS, test_fs_init_bad_version,
                "FUSE INIT with unsupported major version",
                VIRTIO_SPEC_V1_2, "5.11.6", 1);
