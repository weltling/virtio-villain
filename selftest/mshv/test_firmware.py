# SPDX-License-Identifier: Apache-2.0
"""OpenVMM firmware preparation from the selected build output."""

import contextlib
import io
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from mshv import firmware
from rig import boot


class FirmwareCliTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.output = Path(temporary.name) / "firmware"

    def test_cli_delegates_to_the_shared_pinned_firmware(self):
        with patch.object(boot, "openvmm_firmware",
                          return_value=self.output / "MSVM.fd") as fetch, \
             contextlib.redirect_stdout(io.StringIO()) as output:
            firmware.main(["--output", str(self.output)])
        fetch.assert_called_once_with(self.output)
        self.assertIn(str(self.output / "MSVM.fd"), output.getvalue())

    def test_cli_reports_download_errors(self):
        errors = io.StringIO()
        with patch.object(firmware, "fetch", side_effect=OSError("Network unavailable")), \
             contextlib.redirect_stderr(errors), \
             self.assertRaises(SystemExit) as exit:
            firmware.main(["--output", str(self.output)])
        self.assertEqual(exit.exception.code, 2)
        self.assertIn("OpenVMM firmware preparation failed", errors.getvalue())


if __name__ == "__main__":
    unittest.main()
