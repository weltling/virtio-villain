# SPDX-License-Identifier: Apache-2.0
"""Launch with the namespace TAP, which gives QEMU two queue pairs."""
from virtio.net_lifecycle import RxPeer

vmm_config = RxPeer().configure
