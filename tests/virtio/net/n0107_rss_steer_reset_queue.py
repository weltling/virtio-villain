# SPDX-License-Identifier: Apache-2.0
from virtio.lifecycle import ready, wait_phase, write_token
from virtio.net_lifecycle import RxPeer

SUPPORTED_BACKENDS = ("ch", "qemu", "openvmm")
peer = RxPeer()


def vmm_config():
    config = peer.configure()
    config["opts"]["net_rss"] = True
    return config


def run(ctx):
    ready(ctx)
    write_token(ctx, "vv-n0107-start")
    if not peer.receive(ctx, "vv-n0107-first-ready", 1):
        return
    if not peer.receive(ctx, "vv-n0107-reset-ready", 2):
        return
    write_token(ctx, "vv-n0107-injected")
    if wait_phase(ctx, "vv-n0107-checked"):
        write_token(ctx, "vv-n0107-verified")
