/* SPDX-License-Identifier: Apache-2.0 */
/*
 * CR0044: crypto_akcipher_keylen_zero
 *
 * Fault injection. Spec 5.9.10 lets the driver create an akcipher
 * session with a key of the stated length. A zero length key gives the
 * parser nothing to work with and must be rejected rather than
 * dereferenced. Post an RSA create session with keylen zero and verify
 * the host survives. The device outcome is up to it: PASS, REJECT and
 * WEDGED are all acceptable as long as the next test can still run. Most
 * valuable under an ASan VMM with akcipher enabled. Skips on Cloud
 * Hypervisor, when the akcipher service is not advertised, and when RSA
 * is not advertised.
 */
#include "villain/virtio_test.h"

static test_result_t test_crypto_akcipher_keylen_zero(struct virtio_dev *dev)
{
    if (!dev->device_cfg)
        return TEST_SKIP;
    volatile struct virtio_crypto_config *cfg =
        (volatile struct virtio_crypto_config *)dev->device_cfg;
    if (!(cfg->crypto_services & (1u << VIRTIO_CRYPTO_SERVICE_AKCIPHER)))
        return TEST_SKIP;
    if (!(cfg->akcipher_algo & (1u << VIRTIO_CRYPTO_AKCIPHER_RSA)))
        return TEST_SKIP;

    struct vring cvr;
    vring_alloc(&cvr, 16);
    vring_attach(dev, &cvr, (uint16_t)cfg->max_dataqueues);

    struct virtio_crypto_op_ctrl_req *req = rig_alloc_pages(1);
    uint8_t *key = rig_alloc_pages(1);
    struct virtio_crypto_session_input *sin = rig_alloc_pages(1);
    req->header.opcode = VIRTIO_CRYPTO_AKCIPHER_CREATE_SESSION;
    req->header.algo = VIRTIO_CRYPTO_AKCIPHER_RSA;
    req->u.akcipher_create.para.algo = VIRTIO_CRYPTO_AKCIPHER_RSA;
    req->u.akcipher_create.para.keytype = VIRTIO_CRYPTO_AKCIPHER_KEY_TYPE_PUBLIC;
    req->u.akcipher_create.para.keylen = 0;
    req->u.akcipher_create.para.rsa.padding_algo = VIRTIO_CRYPTO_RSA_RAW_PADDING;
    req->u.akcipher_create.para.rsa.hash_algo = VIRTIO_CRYPTO_RSA_NO_HASH;
    sin->status = 0xFF;

    vv_desc(&cvr, 0, req, sizeof(*req), VRING_DESC_F_NEXT, 1);
    vv_desc(&cvr, 1, key, 16, VRING_DESC_F_NEXT, 2);
    vv_desc(&cvr, 2, sin, sizeof(*sin), VRING_DESC_F_WRITE, 0);
    vring_raw_set_avail(&cvr, 0, 0);
    vring_raw_set_avail_idx(&cvr, 1);

    test_result_t r = vv_kick_and_wait(dev, &cvr, 0, VV_TIMEOUT_MS);
    if (r == TEST_FAIL)
        TFAIL("device reported failure on a zero length akcipher key");
    if (r == TEST_PASS || r == TEST_WEDGED)
        return r;
    TREJECT("no device response within timeout");
}

REGISTER_TEST_DEV(CR0044, VIRTIO_PCI_DEVICE_CRYPTO,
                  test_crypto_akcipher_keylen_zero,
                  "A zero length akcipher key keeps the host alive",
                  VIRTIO_SPEC_V1_2, "5.9.10");
