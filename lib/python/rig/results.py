# SPDX-License-Identifier: Apache-2.0
"""Guest verdict parsing, retry folding and machine readable reports."""

import json
import re
import xml.etree.ElementTree as ET

VERDICTS = ("XPASS", "XFAIL", "FAIL", "REJECT", "WEDGED", "SKIP", "PASS")
FAILURES = frozenset({"FAIL", "WEDGED", "XPASS"})
SKIPPED = frozenset({"SKIP", "XFAIL"})
MARKER = re.compile(r"\[(?:%s)\]" % "|".join(VERDICTS))
KERNEL_LOG = r"\[\s*\d+\.\d+\][^\n]*(?:\n|$)"

# Verdict severity, most severe first. Used to pick a representative
# verdict when every retry of a test failed but with a different kind.
_RANK = {
    "FAIL": 0, "WEDGED": 1, "XPASS": 2,
    "REJECT": 4, "PASS": 5, "SKIP": 6, "XFAIL": 7,
}
_COUNTS = (
    ("pass", "PASS"), ("fail", "FAIL"), ("reject", "REJECT"),
    ("wedged", "WEDGED"), ("skip", "SKIP"), ("xfail", "XFAIL"),
    ("xpass", "XPASS"),
)


def guest_marker(tag):
    """The marker a guest prints once it started, [TAG]."""
    return f"[{tag}]"


def attempts_prefix(tag):
    """The first line of a retried result, followed by every attempt verdict."""
    return f"{guest_marker(tag)} attempts: "


def timeout_marker(tag):
    """Text that marks output of a VM the deadline stopped."""
    return f"{guest_marker(tag)} TIMEOUT after"


def timeout_note(tag, seconds):
    """Line appended to the output of a VM the deadline stopped."""
    return f"\n{timeout_marker(tag)} {seconds}s\n"


def status_rank(status):
    return _RANK.get(status, 99)


def remove_spliced_lines(output, pattern):
    """Remove matching log lines while retaining any verdict text inside them."""
    def replace(match):
        line = match.group(0)
        marker = MARKER.search(line)
        if not marker:
            return ""
        return line[marker.start():].rstrip("\n")

    return re.sub(pattern, replace, output)


def clean_output(output, log_patterns=(KERNEL_LOG,)):
    """Remove host and guest log lines that can splice into verdict markers.

    A VMM can write its own log lines into the console stream at any
    character boundary. Each pattern matches one such log line.
    """
    for pattern in log_patterns:
        output = remove_spliced_lines(output, pattern)
    return output


def parse_verdict(output, returncode, tag, log_patterns=(KERNEL_LOG,)):
    """Return the first guest verdict of a single test run.

    Without a verdict a run killed by a signal or one that never reached
    the guest harness is a FAIL. A guest that started but stopped
    reporting is WEDGED.
    """
    cleaned = clean_output(output, log_patterns)
    match = re.search(r"\[(%s)\]" % "|".join(VERDICTS), cleaned)
    if match:
        return match.group(1)
    if returncode < 0 or guest_marker(tag) not in cleaned:
        return "FAIL"
    return "WEDGED"


def parse_batch(output, names, log_patterns=(KERNEL_LOG,)):
    """Map each test name to its verdict. Missing tests are WEDGED."""
    cleaned = clean_output(output, log_patterns)
    verdicts = {}
    for name in names:
        marker = re.search(
            r"\[(%s)\]\s+%s(?![A-Za-z0-9_])" % ("|".join(VERDICTS), re.escape(name)),
            cleaned)
        verdicts[name] = marker.group(1) if marker else "WEDGED"
    return verdicts


class VerdictScanner:
    """Track which tests printed a complete verdict line in a growing stream.

    Each call scans only the new tail plus an overlap, so a verdict line
    split across reads or by a log line is still found without
    rescanning the whole stream. A verdict counts only with its full
    line so stopping the VM cannot truncate a skip reason.
    """

    OVERLAP = 8192

    def __init__(self, names, log_patterns=(KERNEL_LOG,)):
        self.wanted = {name.encode() for name in names}
        self.reported = set()
        self.done = False
        self._scanned = 0
        self._logs = [re.compile(pattern.encode()) for pattern in log_patterns]
        escaped = sorted((re.escape(name) for name in self.wanted), key=len, reverse=True)
        self._verdicts = re.compile(
            rb"\[(?:%s)\]\s+(" % "|".join(VERDICTS).encode()
            + b"|".join(escaped) + rb")(?![A-Za-z0-9_])[^\r\n]*[\r\n]")

    @staticmethod
    def _strip(match):
        line = match.group(0)
        marker = re.search(MARKER.pattern.encode(), line)
        return line[marker.start():].rstrip(b"\n") if marker else b""

    def complete(self, data):
        """Scan the stream so far and return True once every test reported."""
        if self.done:
            return True
        tail = data[max(self._scanned - self.OVERLAP, 0):]
        for pattern in self._logs:
            tail = pattern.sub(self._strip, tail)
        self.reported.update(match.group(1) for match in self._verdicts.finditer(tail))
        self._scanned = len(data)
        self.done = self.wanted <= self.reported
        return self.done


def fold_retries(name, statuses, details, tag):
    """Combine a failing test with its solo reruns into one result.

    statuses lists the verdict of every attempt in order. When the last
    attempt is acceptable its verdict is reported and the attempts note
    marks the result as retried. When every attempt failed the most
    severe failure is reported. details holds the (status, output) of
    attempts whose output belongs to this test alone. The attached
    output prefers the most severe solo failure, otherwise the last solo
    rerun.
    """
    note = attempts_prefix(tag) + ", ".join(statuses) + "\n"
    if statuses[-1] not in FAILURES:
        verdict = statuses[-1]
    else:
        verdict = min(statuses, key=status_rank)
    fails = [(status, output) for status, output in details
             if status in FAILURES and output]
    if fails:
        detail = min(fails, key=lambda pair: status_rank(pair[0]))[1]
    elif details:
        detail = details[-1][1] or ""
    else:
        detail = ""
    return (name, verdict, note + detail)


def recovered_on_retry(status, output, tag):
    """True if a result failed first and recovered on a rerun."""
    return (status not in FAILURES
            and bool(output) and output.startswith(attempts_prefix(tag)))


def xml_safe(text):
    """Drop code points that XML 1.0 forbids so the report stays valid."""
    return "".join(
        ch for ch in text
        if ch in ("\t", "\n", "\r")
        or 0x20 <= ord(ch) <= 0xD7FF
        or 0xE000 <= ord(ch) <= 0xFFFD
        or 0x10000 <= ord(ch) <= 0x10FFFF
    )


def results_doc(results, test_info, *, tool, backend, vmm, tag, triage=None, rig=None):
    """Normalize (name, status, output) results into a JSON document.

    test_info maps a test name to (description, spec_version,
    spec_section). Output is kept only for non PASS verdicts. When
    triage is given each failing verdict carries the security tier and
    rationale that triage returns for its output. rig is the
    rig.revision.current() record of the Rig that ran the tests.
    """
    tests = []
    for name, status, output in results:
        desc, ver, sec = test_info.get(name, ("", "", ""))
        retried = recovered_on_retry(status, output or "", tag)
        out = (output or "") if status != "PASS" else ""
        security = None
        if triage and status in FAILURES:
            tier, why = triage(out)
            security = {"tier": tier, "rationale": why}
        tests.append({
            "name": name,
            "status": status,
            "retried": retried,
            "description": desc,
            "spec_version": ver,
            "spec_section": sec,
            "output": out,
            "security": security,
        })
    counts = {key: sum(1 for test in tests if test["status"] == status)
              for key, status in _COUNTS}
    counts["retried"] = sum(1 for test in tests if test["retried"])
    doc = {
        "tool": tool,
        "backend": backend,
        "vmm": vmm,
        "total": len(tests),
        "counts": counts,
        "tests": tests,
    }
    if rig is not None:
        doc["rig"] = rig
    return doc


def format_json(doc):
    return json.dumps(doc, indent=2)


def format_junit(doc):
    """Render a results document as JUnit XML.

    FAIL, WEDGED and XPASS map to failure elements. SKIP and XFAIL map
    to skipped elements. PASS and REJECT are plain passing test cases.
    """
    counts = doc["counts"]
    attrs = {
        "name": doc["tool"],
        "tests": str(doc["total"]),
        "failures": str(counts["fail"] + counts["wedged"] + counts["xpass"]),
        "errors": "0",
        "skipped": str(counts["skip"] + counts["xfail"]),
    }
    root = ET.Element("testsuites", attrs)
    suite = ET.SubElement(root, "testsuite", attrs)
    rig = doc.get("rig")
    if rig:
        properties = ET.SubElement(suite, "properties")
        for name, value in (("rig.commit", rig["commit"]),
                            ("rig.dirty", str(rig["dirty"]).lower())):
            ET.SubElement(properties, "property", {"name": name, "value": value})
    classname = f"{doc['tool']}.{doc['backend']}"
    for test in doc["tests"]:
        case = ET.SubElement(suite, "testcase", {
            "classname": classname,
            "name": test["name"],
            "time": "0",
        })
        status = test["status"]
        if status in FAILURES:
            security = test.get("security")
            attrs = {"type": status, "message": test["description"] or status}
            prefix = ""
            if security:
                attrs["security"] = security["tier"]
                prefix = f"security: {security['tier']} -- {security['rationale']}\n\n"
            node = ET.SubElement(case, "failure", attrs)
            node.text = xml_safe(prefix + test["output"])
        elif status in SKIPPED:
            node = ET.SubElement(case, "skipped", {"message": status})
            if test["output"]:
                node.text = xml_safe(test["output"])
    return '<?xml version="1.0" encoding="UTF-8"?>\n' + ET.tostring(root, encoding="unicode")
