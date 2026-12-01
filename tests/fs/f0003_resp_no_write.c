/* SPDX-License-Identifier: Apache-2.0 */
/*
 * F0003: virtio-fs request with non writable response descriptor.
 *
 * Submit a FUSE INIT chain whose response slot lacks the WRITE
 * flag. The device must reject the chain rather than write to
 * a read only buffer.
 */
#include "villain/virtio_test.h"
#include "villain/fuse.h"

static test_result_t test_fs_resp_no_write(struct virtio_dev *dev,
                                           struct vring *vr)
{
    uint8_t *page = rig_alloc_pages(1);
    struct fuse_in_header_min *hdr = (struct fuse_in_header_min *)page;
    memset(page, 0, 4096);
    hdr->len    = sizeof(*hdr) + 16;
    hdr->opcode = FUSE_INIT;
    hdr->unique = 1;

    uint64_t hdr_phys  = rig_virt_to_phys(page);
    uint64_t resp_phys = hdr_phys + 256;

    vring_raw_set_desc(vr, 0, hdr_phys, hdr->len, VRING_DESC_F_NEXT, 1);
    /* Response slot without WRITE - device must reject. */
    vring_raw_set_desc(vr, 1, resp_phys, 256, 0, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q(F0003, VIRTIO_PCI_DEVICE_FS, test_fs_resp_no_write,
                "FS response without WRITE flag",
                VIRTIO_SPEC_V1_2, "2.7.5.3", 1);
