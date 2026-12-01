/* SPDX-License-Identifier: Apache-2.0 */
/*
 * CR0040: crypto_encrypt_src_dst_alias
 *
 * Fault injection. Spec 5.9.8 supplies separate source and destination
 * buffers for a cipher op. Pointing both at the same guest memory asks
 * the device to encrypt in place. It must either handle the aliasing or
 * reject the request rather than corrupt its own bookkeeping or crash
 * the host. Post an encrypt whose source and destination descriptors
 * address the same buffer and verify the host survives. The device
 * outcome is up to it: PASS, REJECT and WEDGED are all acceptable as
 * long as the next test can still run. Most valuable under an ASan VMM.
 * Skips on Cloud Hypervisor and when the cipher service is not
 * advertised.
 */
#include "villain/virtio_test.h"

static test_result_t test_crypto_src_dst_alias(struct virtio_dev *dev,
                                               struct vring *vr)
{
    if (!dev->device_cfg)
        return TEST_SKIP;
    volatile struct virtio_crypto_config *cfg =
        (volatile struct virtio_crypto_config *)dev->device_cfg;
    if (!(cfg->crypto_services & (1u << VIRTIO_CRYPTO_SERVICE_CIPHER)))
        return TEST_SKIP;

    struct virtio_crypto_op_data_req *dreq = rig_alloc_pages(1);
    uint8_t *iv = rig_alloc_pages(1);
    uint8_t *buf = rig_alloc_pages(1);
    struct virtio_crypto_inhdr *inhdr = rig_alloc_pages(1);

    dreq->header.opcode = VIRTIO_CRYPTO_CIPHER_ENCRYPT;
    dreq->header.algo = VIRTIO_CRYPTO_CIPHER_AES_CBC;
    dreq->header.session_id = 0;
    dreq->u.sym_cipher.para.iv_len = 16;
    dreq->u.sym_cipher.para.src_data_len = 16;
    dreq->u.sym_cipher.para.dst_data_len = 16;
    dreq->u.sym_cipher.op_type = VIRTIO_CRYPTO_SYM_OP_CIPHER;
    memset(buf, 0x41, 16);
    inhdr->status = 0xFF;

    /* Source and destination point at the same buffer. */
    uint64_t buf_phys = rig_virt_to_phys(buf);
    vv_desc(vr, 0, dreq, sizeof(*dreq), VRING_DESC_F_NEXT, 1);
    vv_desc(vr, 1, iv, 16, VRING_DESC_F_NEXT, 2);
    vring_raw_set_desc(vr, 2, buf_phys, 16,
                       VRING_DESC_F_NEXT, 3);
    vring_raw_set_desc(vr, 3, buf_phys, 16,
                       VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 4);
    vv_desc(vr, 4, inhdr, sizeof(*inhdr), VRING_DESC_F_WRITE, 0);
    test_result_t r = vv_submit_and_wait(dev, vr, 0);
    if (r == TEST_FAIL)
        TFAIL("device reported failure on an aliased source and destination");
    if (r == TEST_PASS || r == TEST_WEDGED)
        return r;
    TREJECT("no device response within timeout");
}

REGISTER_TEST(CR0040, VIRTIO_PCI_DEVICE_CRYPTO,
              test_crypto_src_dst_alias,
              "An aliased source and destination keeps the host alive",
              VIRTIO_SPEC_V1_2, "5.9.8");
