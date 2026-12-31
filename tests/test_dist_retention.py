import io
import json
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import zipfile

from backend.application_updates import release_url, sha256
from tools import dist_retention as retention


class DistRetentionTests(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        self.dist = self.root / 'dist'
        self.dist.mkdir()
        self.enterContext(patch.object(retention, 'DIST', self.dist))
        self.enterContext(redirect_stdout(io.StringIO()))
        self.errors = self.enterContext(redirect_stderr(io.StringIO()))
        self.released = self.package('0.4.8')
        self.publish(self.dist, '0.4.8', self.released)

    def package(self, v):
        backend = self.dist / f'151500px-menu-Backend-{v}.zip'
        plugin = self.dist / f'151500px-menu-UXP-{v}.zip'
        plugin.write_bytes(v.encode())
        with zipfile.ZipFile(backend, 'w') as bundle:
            bundle.write(plugin, plugin.name)
        checksum = backend.with_suffix('.zip.sha256')
        checksum.write_text(f'{sha256(backend)}  {backend.name}\n', 'ascii')
        return backend, checksum, plugin

    def publish(self, directory, v, files):
        tag = 'v' + v
        assets = []
        release = dict(id=123, tag_name=tag, draft=False, prerelease=False, assets=assets)
        manifest = directory / retention.MANIFEST
        for path in (*files, manifest):
            if path == manifest:
                manifest.write_text(json.dumps(release), 'utf-8')
            assets.append(dict(id=len(assets) + 1, name=path.name, size=path.stat().st_size,
                               state='uploaded', browser_download_url=release_url(tag, path.name),
                               digest='sha256:' + sha256(path)))
        (directory / retention.PUBLIC).write_text(json.dumps(release), 'utf-8')

    def test_only_old_versioned_packages_are_removed(self):
        candidate = self.package('0.4.10')
        old = self.package('0.4.9')  # Newer mtime, lower version.
        old[2].unlink()
        unrelated = ['151500px-menu.exe.sha256', '151500px-menu-Backend-0.4.7.zip.bak',
                     '151500px-menu-UXP-0.4.6-test.zip', 'other-0.4.7.zip']
        for name in unrelated:
            (self.dist / name).touch()
        subdir = self.dist / '151500px-menu'
        subdir.mkdir()
        (subdir / old[0].name).touch()
        (self.dist / '151500px-menu-Backend-0.4.5.zip').mkdir()
        before = set(self.dist.iterdir())
        retention.clean_dist(dry_run=True)
        self.assertEqual(set(self.dist.iterdir()), before)
        retention.clean_dist()
        retention.clean_dist()
        self.assertEqual(set(self.dist.iterdir()), before.difference(old))
        self.assertTrue(all(p.exists() for p in (*candidate, *self.released, subdir / old[0].name)))
        self.assertEqual(self.errors.getvalue(), '')

    def test_staged_release_updates_records_and_collapses_to_one_version(self):
        current = self.package('0.4.10')
        stage = self.root / 'release'
        stage.mkdir()
        self.publish(stage, '0.4.10', current)
        records = {p.name: p.read_bytes() for p in stage.iterdir()}
        retention.clean_dist(published_from=stage)
        self.assertEqual(self.errors.getvalue(), '')
        self.assertEqual(set(self.dist.iterdir()), {*current, *(self.dist / n for n in records)})
        for name, content in records.items():
            self.assertEqual((self.dist / name).read_bytes(), content)
        newer = self.package('0.4.11')
        retention.clean_dist()
        self.assertTrue(all(p.exists() for p in (*current, *newer)))
        self.assertEqual(self.errors.getvalue(), '')

    def test_broken_or_unconfirmed_inputs_never_evict_existing_packages(self):
        self.package('0.4.9')
        latest = self.package('0.4.10')
        public = self.dist / retention.PUBLIC
        manifest = self.dist / retention.MANIFEST
        draft = json.dumps(dict(json.loads(public.read_bytes()), draft=True)).encode()
        for path, bad in [(public, None), (public, b'{'), (public, draft), (manifest, b'{}'),
                          (manifest, manifest.read_bytes() + b' '), (self.released[2], b'changed'),
                          (latest[0], b'partial'), (latest[1], None), (latest[2], b'other')]:
            with self.subTest(path=path.name, bad=bad):
                original = path.read_bytes()
                if bad is None:
                    path.unlink()
                else:
                    path.write_bytes(bad)
                before = set(self.dist.iterdir())
                retention.clean_dist()
                self.assertEqual(set(self.dist.iterdir()), before)
                path.write_bytes(original)


if __name__ == '__main__':
    unittest.main()
