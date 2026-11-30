# SPDX-License-Identifier: Apache-2.0
"""Prepare or remove the rig dependency and build outputs without rig."""

import argparse
from pathlib import Path
import subprocess
import sys

from . import bootstrap


def main(argv=None):
    parser = argparse.ArgumentParser(prog=f"python3 -m {__package__}", description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("path", help="Print the rig directory without fetching")
    deps = actions.add_parser("deps", help="Fetch and validate the pinned rig revision")
    deps.add_argument("--offline", action="store_true", help="Validate without fetching")
    outputs = actions.add_parser("clean", help="Remove generated outputs")
    outputs.add_argument("outputs", nargs="+", type=Path)
    actions.add_parser("clean-deps", help="Remove the managed rig checkouts")
    args = parser.parse_args(argv)
    try:
        if args.action == "path":
            print(bootstrap.resolve())
        elif args.action == "deps":
            if bootstrap.override() is not None:
                print(f"Using RIG_DIR {bootstrap.override()}. Nothing fetched.",
                      file=sys.stderr)
            else:
                bootstrap.provision(args.offline)
        elif args.action == "clean":
            bootstrap.clean(args.outputs)
        else:
            bootstrap.clean_deps()
    except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2
    return 0


sys.exit(main())
