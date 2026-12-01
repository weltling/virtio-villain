/* SPDX-License-Identifier: Apache-2.0 */
#include "villain/sound_util.h"

static test_result_t test_tx_wrong_desc_order(struct virtio_dev *dev,
                                              struct vring *control_vr,
                                              struct vring *tx_vr)
{
    struct virtio_snd_pcm_info info;
    uint32_t stream_id;
    test_result_t result = snd_find_pcm_stream(
        dev, control_vr, VIRTIO_SND_D_OUTPUT, &stream_id, &info);
    if (result != TEST_PASS)
        return result;

    struct virtio_snd_pcm_xfer *xfer = rig_alloc_pages(1);
    uint8_t *data = rig_alloc_pages(1);
    struct virtio_snd_pcm_status *status = rig_alloc_pages(1);
    uint16_t used_idx = tx_vr->used->idx;
    xfer->stream_id = stream_id;
    memset(status, 0xff, sizeof(*status));
    vv_desc(tx_vr, 0, status, sizeof(*status),
            VRING_DESC_F_NEXT | VRING_DESC_F_WRITE, 1);
    vv_desc(tx_vr, 1, xfer, sizeof(*xfer), VRING_DESC_F_NEXT, 2);
    vv_desc(tx_vr, 2, data, 1024, 0, 0);
    vring_submit(tx_vr, 0);

    return snd_wait_pcm_safe(
        dev, tx_vr, used_idx, sizeof(*status), status, sizeof(*status));
}

REGISTER_TEST_CONTROL_Q(SND0093, VIRTIO_PCI_DEVICE_SND,
                        test_tx_wrong_desc_order,
                        "Safely handle writable descriptor before TX data",
                        VIRTIO_SPEC_V1_2, "2.7.5.2", 2);
