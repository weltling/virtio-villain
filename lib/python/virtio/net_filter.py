# SPDX-License-Identifier: Apache-2.0
"""Host side of the receive filter rounds in net_filter_helpers.h."""

from virtio.lifecycle import ready, wait_phase, write_token
from virtio.net_lifecycle import ETHERTYPE, SOURCE, frame, tag

DEVICE = bytes.fromhex("025656565601")
OTHER = bytes.fromhex("025656565602")
NEW = bytes.fromhex("025656565603")
UNLISTED = bytes.fromhex("025656565604")
MULTICAST = bytes.fromhex("01005e000001")
MULTICAST_OTHER = bytes.fromhex("01005e000002")
BROADCAST = b"\xff" * 6
SENTINEL = 0xFFFF


def vlan_frame(number, destination, vid):
    """Return a frame with one 802.1Q tag that carries a numbered tag."""
    return (destination + SOURCE + b"\x81\x00" + vid.to_bytes(2, "big") +
            ETHERTYPE + b"\x42" * 24 + tag(number))


def run_rounds(ctx, peer, name, rounds):
    """Send each round after the guest is ready, ending with a sentinel.

    rounds holds (frames, sentinel destination) pairs, where frames is a
    list of (number, frame bytes).
    """
    ready(ctx)
    write_token(ctx, f"vv-{name}-start")
    for index, (frames, destination) in enumerate(rounds, 1):
        if not wait_phase(ctx, f"vv-{name}-round-{index}-ready"):
            return
        for number, data in frames:
            peer.send_frame(ctx, data, str(number))
        peer.send_frame(ctx, frame(SENTINEL, destination), "sentinel")


def addressed(number, destination):
    return number, frame(number, destination)
