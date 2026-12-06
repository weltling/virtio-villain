# SPDX-License-Identifier: Apache-2.0
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
FRAME = (b"\xff" * 6 + b"\x02" * 6 + bytes.fromhex("88a800648100 00c80800".replace(" ", ""))
         + b"\0" * 46)
peer = RxPeer()
vmm_config = peer.configure


def run(ctx):
    peer.expect_tx(ctx, "n0201", [FRAME])
