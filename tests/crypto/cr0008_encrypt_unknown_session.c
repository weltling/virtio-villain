/* SPDX-License-Identifier: Apache-2.0 */
/*
 * CR0008: crypto_encrypt_unknown_session
 *
 * Spec 5.9.8: a data queue operation that names a session id the device
 * never issued must be rejected with a non OK status rather than
 * processed or crashed on. Submit a cipher encrypt on a data queue with
 * a bogus session id and verify the device responds with a non OK
 * status. Skips on Cloud Hypervisor and when the cipher service is not
 * offered; passes under QEMU. This path needs no crypto library.
 */
#include "villain/virtio_test.h"

static test_result_t test_crypto_encrypt_unknown(struct virtio_dev *dev,
                                                 struct vring *vr)
{
    if (!dev->device_cfg)
        return TEST_SKIP;
    volatile struct virtio_crypto_config *cfg =
        (volatile struct virtio_crypto_config *)dev->device_cfg;
    if (!(cfg->crypto_services & (1u << VIRTIO_CRYPTO_SERVICE_CIPHER)))
        return TEST_SKIP;

    struct virtio_crypto_op_data_req *req = rig_alloc_pages(1);
    uint8_t *iv = rig_alloc_pages(1);
    uint8_t *src = rig_alloc_pages(1);
    uint8_t *dst = rig_alloc_pages(1);
    struct virtio_crypto_inhdr *inhdr = rig_alloc_pages(1);

    req->header.opcode = VIRTIO_CRYPTO_CIPHER_ENCRYPT;
    req->header.algo = VIRTIO_CRYPTO_CIPHER_AES_CBC;
    req->header.session_id = 0xdeadbeefcafef00dULL;
    req->u.sym_cipher.para.iv_len = 16;
    req->u.sym_cipher.para.src_data_len = 16;
    req->u.sym_cipher.para.dst_data_len = 16;
    req->u.sym_cipher.op_type = VIRTIO_CRYPTO_SYM_OP_CIPHER;
    memset(src, 0x41, 16);
    inhdr->status = 0xFF;

    vv_desc(vr, 0, req, sizeof(*req), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, iv, 16, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, src, 16, VRING_DESC_F_NEXT, 3);
    vv_desc(vr, 3, dst, 16, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 4);
    vv_desc(vr, 4, inhdr, sizeof(*inhdr), VRING_DESC_F_WRITE, 0);
    vring_submit(vr, 0);

    if (vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS) != TEST_PASS)
        return TEST_REJECT;
    if (inhdr->status == VIRTIO_CRYPTO_OK)
        TFAIL("device acked OK for an op on an unknown session");

    return TEST_PASS;
}

REGISTER_TEST(CR0008, VIRTIO_PCI_DEVICE_CRYPTO, test_crypto_encrypt_unknown,
              "Data op on an unknown session is rejected gracefully",
              VIRTIO_SPEC_V1_2, "5.9.8");
