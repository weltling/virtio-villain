/* SPDX-License-Identifier: Apache-2.0 */
/*
 * CR0050: crypto_akcipher_dst_overflow
 *
 * Fault injection. Spec 5.9.8.7 carries the destination length in the
 * akcipher data request. A request whose destination length is enormous
 * while the destination descriptor is small must not drive the device to
 * write past the buffer. This is the write side companion to the source
 * length case. Post an RSA encrypt on the data queue with dst_data_len
 * 0xffffffff over a 16 byte destination and verify the host survives.
 * The device outcome is up to it: PASS, REJECT and WEDGED are all
 * acceptable as long as the next test can still run. Exercises the
 * akcipher data dispatch. Most valuable under an ASan VMM with akcipher
 * enabled. Skips on Cloud Hypervisor, when the akcipher service is not
 * advertised, and when RSA is not advertised.
 */
#include "villain/virtio_test.h"

static test_result_t test_crypto_akcipher_dst_overflow(struct virtio_dev *dev,
                                                       struct vring *vr)
{
    if (!dev->device_cfg)
        return TEST_SKIP;
    volatile struct virtio_crypto_config *cfg =
        (volatile struct virtio_crypto_config *)dev->device_cfg;
    if (!(cfg->crypto_services & (1u << VIRTIO_CRYPTO_SERVICE_AKCIPHER)))
        return TEST_SKIP;
    if (!(cfg->akcipher_algo & (1u << VIRTIO_CRYPTO_AKCIPHER_RSA)))
        return TEST_SKIP;

    struct virtio_crypto_op_data_req *dreq = rig_alloc_pages(1);
    uint8_t *src = rig_alloc_pages(1);
    uint8_t *dst = rig_alloc_pages(1);
    struct virtio_crypto_inhdr *inhdr = rig_alloc_pages(1);

    dreq->header.opcode = VIRTIO_CRYPTO_AKCIPHER_ENCRYPT;
    dreq->header.algo = VIRTIO_CRYPTO_AKCIPHER_RSA;
    dreq->header.session_id = 0;
    dreq->u.akcipher.para.src_data_len = 16;
    dreq->u.akcipher.para.dst_data_len = 0xffffffffu;
    memset(src, 0x41, 16);
    inhdr->status = 0xFF;

    vv_desc(vr, 0, dreq, sizeof(*dreq), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, src, 16, VRING_DESC_F_NEXT, 2);
    vv_desc(vr, 2, dst, 16, VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 3);
    vv_desc(vr, 3, inhdr, sizeof(*inhdr), VRING_DESC_F_WRITE, 0);
    test_result_t r = vv_submit_and_wait(dev, vr, 0);
    if (r == TEST_FAIL)
        TFAIL("device reported failure on an oversized akcipher destination");
    if (r == TEST_PASS || r == TEST_WEDGED)
        return r;
    TREJECT("no device response within timeout");
}

REGISTER_TEST(CR0050, VIRTIO_PCI_DEVICE_CRYPTO,
              test_crypto_akcipher_dst_overflow,
              "An oversized akcipher destination length keeps the host alive",
              VIRTIO_SPEC_V1_2, "5.9.8.7");
