/* SPDX-License-Identifier: Apache-2.0 */
/*
 * V0088: stream RW with large (4096 byte) payload.
 *
 * Send CONNECT then RW with 4096 bytes of data. Tests the device
 * handles a full page payload on an established connection.
 */
#include "villain/virtio_test.h"

static test_result_t test_vsock_large(struct virtio_dev *dev, struct vring *vr)
{
    struct virtio_vsock_hdr *conn = rig_alloc_pages(1);
    conn->src_cid = 3; conn->dst_cid = 2;
    conn->src_port = 7700; conn->dst_port = 7700;
    conn->len = 0; conn->type = VIRTIO_VSOCK_TYPE_STREAM;
    conn->op = VIRTIO_VSOCK_OP_REQUEST;
    conn->flags = 0; conn->buf_alloc = 65536; conn->fwd_cnt = 0;

    vv_desc(vr, 0, conn, sizeof(*conn), 0, 0);
    test_result_t r = vv_submit_and_wait(dev, vr, 0);
    if (r != TEST_PASS) return r;

    struct virtio_vsock_hdr *rw = rig_alloc_pages(1);
    uint8_t *payload = rig_alloc_pages(1);
    rw->src_cid = 3; rw->dst_cid = 2;
    rw->src_port = 7700; rw->dst_port = 7700;
    rw->len = 4096; rw->type = VIRTIO_VSOCK_TYPE_STREAM;
    rw->op = VIRTIO_VSOCK_OP_RW;
    rw->flags = 0; rw->buf_alloc = 65536; rw->fwd_cnt = 0;
    memset(payload, 0x42, 4096);

    vv_desc(vr, 0, rw, sizeof(*rw), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, payload, 4096, 0, 0);
    vring_raw_set_avail(vr, 1, 0);
    vring_raw_set_avail_idx(vr, 2);

    return vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS);
}

REGISTER_TEST(V0088, VIRTIO_PCI_DEVICE_VSOCK, test_vsock_large,
              "Stream RW with 4096 byte payload",
              VIRTIO_SPEC_V1_2, "5.10.6.3");
