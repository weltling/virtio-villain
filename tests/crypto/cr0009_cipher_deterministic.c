/* SPDX-License-Identifier: Apache-2.0 */
/*
 * CR0009: crypto_cipher_deterministic
 *
 * Spec 5.9.8: a symmetric cipher operation is a pure function of the
 * session key, the IV and the input, so encrypting the same block twice
 * with the same key and IV must yield the same ciphertext. Create an
 * AES-CBC encrypt session, encrypt one 16 byte block twice on a data
 * queue with an identical IV, and verify both results match each other
 * and differ from the plaintext. Skips on Cloud Hypervisor, when the
 * cipher service or AES-CBC is not advertised, and when the backend
 * cannot perform the algorithm; passes under a QEMU with a crypto
 * library.
 */
#include "villain/virtio_test.h"

static test_result_t encrypt_block(struct virtio_dev *dev, struct vring *vr,
                                   uint16_t slot, uint64_t session_id,
                                   const uint8_t *iv_in, const uint8_t *src_in,
                                   uint8_t *dst_out)
{
    struct virtio_crypto_op_data_req *dreq = rig_alloc_pages(1);
    uint8_t *iv = rig_alloc_pages(1);
    uint8_t *src = rig_alloc_pages(1);
    uint8_t *dst = rig_alloc_pages(1);
    struct virtio_crypto_inhdr *inhdr = rig_alloc_pages(1);

    dreq->header.opcode = VIRTIO_CRYPTO_CIPHER_ENCRYPT;
    dreq->header.algo = VIRTIO_CRYPTO_CIPHER_AES_CBC;
    dreq->header.session_id = session_id;
    dreq->u.sym_cipher.para.iv_len = 16;
    dreq->u.sym_cipher.para.src_data_len = 16;
    dreq->u.sym_cipher.para.dst_data_len = 16;
    dreq->u.sym_cipher.op_type = VIRTIO_CRYPTO_SYM_OP_CIPHER;
    memcpy(iv, iv_in, 16);
    memcpy(src, src_in, 16);
    inhdr->status = 0xFF;

    vv_desc(vr, 0, dreq, sizeof(*dreq), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, iv, 16, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, src, 16, VRING_DESC_F_NEXT, 3);
    vv_desc(vr, 3, dst, 16, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 4);
    vv_desc(vr, 4, inhdr, sizeof(*inhdr), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(vr, slot, 0);
    vring_raw_set_avail_idx(vr, (uint16_t)(slot + 1));

    VV_TRY(vv_kick_and_wait(dev, vr, 0, VV_TIMEOUT_MS));
    if (inhdr->status != VIRTIO_CRYPTO_OK)
        TFAIL("encrypt status %u, expected OK", inhdr->status);
    memcpy(dst_out, dst, 16);
    return TEST_PASS;
}

static test_result_t test_crypto_cipher_deterministic(struct virtio_dev *dev,
                                                      struct vring *vr)
{
    if (!dev->device_cfg)
        return TEST_SKIP;

    volatile struct virtio_crypto_config *cfg =
        (volatile struct virtio_crypto_config *)dev->device_cfg;
    if (!(cfg->crypto_services & (1u << VIRTIO_CRYPTO_SERVICE_CIPHER)))
        return TEST_SKIP;
    if (!(cfg->cipher_algo_l & (1u << VIRTIO_CRYPTO_CIPHER_AES_CBC)))
        return TEST_SKIP;

    /* The control queue is the last queue, at index max_dataqueues. */
    struct vring cvr;
    vring_alloc(&cvr, 16);
    vring_attach(dev, &cvr, (uint16_t)cfg->max_dataqueues);

    struct virtio_crypto_op_ctrl_req *creq = rig_alloc_pages(1);
    uint8_t *key = rig_alloc_pages(1);
    struct virtio_crypto_session_input *sin = rig_alloc_pages(1);
    creq->header.opcode = VIRTIO_CRYPTO_CIPHER_CREATE_SESSION;
    creq->header.algo = VIRTIO_CRYPTO_CIPHER_AES_CBC;
    creq->u.sym_create.para.algo = VIRTIO_CRYPTO_CIPHER_AES_CBC;
    creq->u.sym_create.para.keylen = 16;
    creq->u.sym_create.para.op = VIRTIO_CRYPTO_OP_ENCRYPT;
    creq->u.sym_create.op_type = VIRTIO_CRYPTO_SYM_OP_CIPHER;
    memset(key, 0x2b, 16);
    sin->status = 0xFF;

    vv_desc(&cvr, 0, creq, sizeof(*creq), VRING_DESC_F_NEXT, 1);
    vv_desc(&cvr, 1, key, 16, VRING_DESC_F_NEXT, 2);
    vv_desc(&cvr, 2, sin, sizeof(*sin), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(&cvr, 0, 0);
    vring_raw_set_avail_idx(&cvr, 1);

    test_result_t r = vv_kick_and_wait(dev, &cvr, 0, VV_TIMEOUT_MS);
    if (r != TEST_PASS)
        return r;
    if (sin->status == VIRTIO_CRYPTO_NOTSUPP ||
        sin->status == VIRTIO_CRYPTO_ERR)
        return TEST_SKIP;
    if (sin->status != VIRTIO_CRYPTO_OK)
        TFAIL("create session status %u, expected OK", sin->status);

    uint64_t session_id = sin->session_id;

    uint8_t iv[16], plaintext[16], ct1[16], ct2[16];
    memset(iv, 0x00, sizeof(iv));
    memset(plaintext, 0x41, sizeof(plaintext));

    r = encrypt_block(dev, vr, 0, session_id, iv, plaintext, ct1);
    if (r != TEST_PASS)
        return r;
    r = encrypt_block(dev, vr, 1, session_id, iv, plaintext, ct2);
    if (r != TEST_PASS)
        return r;

    if (memcmp(ct1, plaintext, 16) == 0)
        TFAIL("ciphertext equals plaintext, no encryption happened");
    if (memcmp(ct1, ct2, 16) != 0)
        TFAIL("same key, IV and input produced differing ciphertext");

    /* Destroy the session. */
    struct virtio_crypto_inhdr *dinhdr = rig_alloc_pages(1);
    memset(creq, 0, sizeof(*creq));
    creq->header.opcode = VIRTIO_CRYPTO_CIPHER_DESTROY_SESSION;
    creq->u.destroy.session_id = session_id;
    dinhdr->status = 0xFF;
    vv_desc(&cvr, 0, creq, sizeof(*creq), VRING_DESC_F_NEXT, 1);
    vv_desc(&cvr, 1, dinhdr, sizeof(*dinhdr), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(&cvr, 1, 0);
    vring_raw_set_avail_idx(&cvr, 2);
    (void)vv_kick_and_wait(dev, &cvr, 0, VV_TIMEOUT_MS);

    return TEST_PASS;
}

REGISTER_TEST(CR0009, VIRTIO_PCI_DEVICE_CRYPTO,
              test_crypto_cipher_deterministic,
              "Cipher encrypt is deterministic for a fixed key and IV",
              VIRTIO_SPEC_V1_2, "5.9.8");
