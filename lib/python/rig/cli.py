# SPDX-License-Identifier: Apache-2.0
"""Shared argument formatting and test selection."""

import argparse
import fnmatch
import re
import sys


class ShortFirstHelpFormatter(argparse.RawDescriptionHelpFormatter):
    def _format_action_invocation(self, action):
        if not action.option_strings or action.nargs == 0:
            return super()._format_action_invocation(action)
        default = self._get_default_metavar_for_optional(action)
        args_string = self._format_args(action, default)
        return ", ".join(action.option_strings) + " " + args_string


def normalize_memory(value):
    value = value.strip().upper()
    match = re.fullmatch(r"(\d+)\s*([KMGTPE])(?:I?B)?", value)
    return f"{match[1]}{match[2]}" if match else value


def canonicalize_tests(tests, known):
    canonical = {name.upper(): name for name in known}
    return ([canonical[name.upper()] for name in tests if name.upper() in canonical],
            [name for name in tests if name.upper() not in canonical])


def expand_groups(patterns, known, flag):
    """Expand group names and globs against known group names.

    A plain name must match a known group exactly or the run exits. A
    glob may match nothing because a category can legitimately be
    empty. Matching is case insensitive.
    """
    expanded = set()
    for pattern in patterns or []:
        low = pattern.lower()
        if any(char in low for char in "*?["):
            expanded.update(name for name in known if fnmatch.fnmatchcase(name, low))
        elif low in known:
            expanded.add(low)
        else:
            sys.exit(f"Unknown test directory for {flag}: {pattern}. "
                     f"Known: {', '.join(sorted(known))}")
    return expanded


def select_tests(tests, includes, excludes, groups=(), exclude_groups=(), *,
                 group_of=None, known_groups=()):
    """Apply include and exclude globs and group filters.

    Includes and groups together form the allow list. Without either
    every test is allowed. Excludes and excluded groups then remove
    tests. group_of maps a test name to its group or None.
    """
    wanted = expand_groups(groups, known_groups, "--dir")
    unwanted = expand_groups(exclude_groups, known_groups, "--exclude-dir")

    def matches(name, patterns):
        return any(fnmatch.fnmatchcase(name.upper(), pattern.upper())
                   for pattern in patterns or [])

    if includes or groups:
        result = [name for name in tests
                  if matches(name, includes)
                  or (wanted and group_of(name) in wanted)]
    else:
        result = list(tests)
    if excludes:
        result = [name for name in result if not matches(name, excludes)]
    if unwanted:
        result = [name for name in result if (group_of(name) or "") not in unwanted]
    return result
