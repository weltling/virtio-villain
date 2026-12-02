# SPDX-License-Identifier: Apache-2.0

import os
from pathlib import Path

# Tag of guest diagnostics, kernel command line options and the [TAG] guest
# marker. It matches RIG_TAG in virtio/virtio_test.h.
TAG = "vv"
PROTOCOL_PREFIX = "VV"


def output_directory(root):
    return (Path(root) / os.environ.get("TARGET", "target") / "virtio").resolve()
