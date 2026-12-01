/* SPDX-License-Identifier: Apache-2.0 */
/*
 * F0001: virtio-fs FUSE INIT on the request queue.
 *
 * Submit a minimal FUSE INIT request on the first request queue
 * (queue index 1, queue 0 is hiprio per spec 5.11). The chain is
 * a read only fuse_in_header + fuse_init_in followed by a
 * writable fuse_out_header + fuse_init_out. The device must
 * forward the message and the daemon must respond.
 */
#include "villain/virtio_test.h"
#include "villain/fuse.h"

static test_result_t test_fs_init(struct virtio_dev *dev,
                                  struct vring *vr)
{
    uint8_t *page = rig_alloc_pages(1);
    struct fuse_in_header *hdr = (struct fuse_in_header *)page;
    struct fuse_init_in *init = (struct fuse_init_in *)(page + sizeof(*hdr));
    uint8_t *resp = page + 256;

    memset(page, 0, 4096);
    hdr->len    = sizeof(*hdr) + sizeof(*init);
    hdr->opcode = FUSE_INIT;
    hdr->unique = 1;
    init->major = 7;
    init->minor = 31;
    init->max_readahead = 4096;
    init->flags = 0;

    uint64_t hdr_phys  = rig_virt_to_phys(page);
    uint64_t resp_phys = rig_virt_to_phys(resp);

    vring_raw_set_desc(vr, 0, hdr_phys, hdr->len, VRING_DESC_F_NEXT, 1);
    vring_raw_set_desc(vr, 1, resp_phys, 256, VRING_DESC_F_WRITE, 0);

    return vv_submit_and_wait(dev, vr, 0);
}

REGISTER_TEST_Q(F0001, VIRTIO_PCI_DEVICE_FS, test_fs_init,
                "FUSE INIT on request queue",
                VIRTIO_SPEC_V1_2, "5.11.6", 1);
