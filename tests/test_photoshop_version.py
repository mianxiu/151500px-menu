from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
from backend.photoshop_version import version_tuple,check_install_hosts

class PhotoshopVersionTests(unittest.TestCase):
    def test_metadata_parsing_does_not_set_eligibility(self):
        for version in ('22.5.0','23.2.9.999','23.3','24.0.1.112','25.0.0','30.0.0'):
            self.assertEqual(version_tuple(version)[0],int(version.split('.')[0]))
        for value in (None,'unavailable','24.x','24.0.1 bad'):
            with self.assertRaises(ValueError):version_tuple(value)

    def test_no_installation_or_wrong_path_rejected(self):
        for paths in ([],['absent/Photoshop.exe'],[__file__]):
            with self.assertRaises(RuntimeError):check_install_hosts(paths)

    def test_all_installations_including_missing_version_metadata(self):
        with tempfile.TemporaryDirectory() as folder:
            paths=[Path(folder)/name/'Photoshop.exe' for name in ('old','current','new','unknown')]
            for p in paths:
                p.parent.mkdir()
                p.touch()
            with patch('backend.photoshop_version.exe_version',side_effect=['22.5.0','23.3.0','30.1.0',OSError()]):
                self.assertEqual([v['version'] for v in check_install_hosts(paths)],['22.5.0','23.3.0','30.1.0',None])
