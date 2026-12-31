import errno
from pathlib import Path
import unittest
from unittest.mock import patch

from backend import main


class StartupPermissionsTests(unittest.TestCase):
    def test_unwritable_profile_or_log_reports_path_before_setup(self):
        runtime = Path("test-profile")
        for path in (runtime, runtime / "service.log"):
            with self.subTest(path=path), \
                    patch.object(main.sys, "argv", ["menu", "--headless"]), \
                    patch.object(main, "runtime_dir", return_value=runtime), \
                    patch.object(Path, "mkdir") as mkdir, \
                    patch.object(main.logging.handlers, "RotatingFileHandler") as log, \
                    patch.object(main.logging, "exception"), \
                    patch.object(main, "run") as run:
                target = mkdir if path == runtime else log
                target.side_effect = PermissionError(errno.EACCES, "denied", str(path))
                with self.assertRaises(SystemExit) as error:
                    main.cli()
                self.assertIn(str(path), str(error.exception))
                self.assertIn("普通权限", str(error.exception))
                run.assert_not_called()
