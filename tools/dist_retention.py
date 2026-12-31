"""Retain the latest complete candidate and the confirmed public release in dist/."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import stat
import sys
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from backend.application_updates import parse_checksum, select_release, sha256, version
from backend.settings import publish_json


DIST = ROOT / 'dist'
PUBLIC = 'public-release.json'
MANIFEST = '151500px-menu-update.json'
PACKAGE = re.compile(r'151500px-menu-(?:Backend|UXP)-([0-9]+\.[0-9]+\.[0-9]+)\.zip(?:\.sha256)?')


def _release(directory):
    # The update manifest alone may still describe a draft being uploaded.
    public = (directory / PUBLIC).read_bytes()
    manifest = (directory / MANIFEST).read_bytes()
    raw = json.loads(public)
    release = select_release(raw, '0.0.0')
    if select_release(json.loads(manifest), '0.0.0') != release:
        raise ValueError('Release records disagree')
    assets = {item['name']: item['digest'] for item in raw['assets']}
    if assets[MANIFEST] != 'sha256:' + hashlib.sha256(manifest).hexdigest():
        raise ValueError('Published manifest checksum mismatch')
    return release['version'], assets, {MANIFEST: manifest, PUBLIC: public}


def _check_package(v, assets=None):
    backend = DIST / f'151500px-menu-Backend-{v}.zip'
    checksum = backend.with_suffix('.zip.sha256')
    plugin = DIST / f'151500px-menu-UXP-{v}.zip'
    digest = sha256(backend)
    if digest != parse_checksum(checksum.read_bytes(), backend.name):
        raise ValueError(f'Backend checksum mismatch for {v}')
    if assets is not None:
        for path, value in ((backend, digest), (checksum, sha256(checksum)), (plugin, sha256(plugin))):
            if assets[path.name] != 'sha256:' + value:
                raise ValueError(f'Local file differs from public release: {path.name}')
    else:
        with zipfile.ZipFile(backend) as bundle:
            if bundle.read(plugin.name) != plugin.read_bytes():
                raise ValueError(f'Bundled UXP differs from {plugin.name}')


def _sync_records(records):
    # Publish can run from an isolated staging folder. Preserve the exact uploaded bytes.
    for name, content in records.items():
        stream = tempfile.NamedTemporaryFile(dir=DIST, delete=False)
        temporary = Path(stream.name)
        try:
            with stream:
                stream.write(content)
            publish_json(temporary, DIST / name)
        finally:
            temporary.unlink(missing_ok=True)


def _regular(path, kind):
    info = path.lstat()
    reparse = getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
    return kind(info.st_mode) and not reparse


def clean_dist(*, published_from=None, dry_run=False):
    """Only process regular, versioned package files directly under this project's dist."""
    try:
        if not DIST.exists() or not _regular(DIST, stat.S_ISDIR) or DIST.resolve() != DIST:
            return
        source = Path(published_from).resolve() if published_from else DIST
        published, assets, records = _release(source)
        if source != DIST and not dry_run:
            _sync_records(records)
        files = {}
        for path in DIST.iterdir():
            match = PACKAGE.fullmatch(path.name)
            if match and _regular(path, stat.S_ISREG):
                files[path] = match[1]
        if not files:
            return
        _check_package(published, assets)
        # Never evict a working candidate for a partial or corrupt higher version.
        latest = max(set(files.values()), key=version)
        if latest != published:
            _check_package(latest)
        obsolete = [path for path, v in files.items() if v not in (latest, published)]
        size = sum(path.stat().st_size for path in obsolete)
        if not dry_run:
            for path in obsolete:
                path.unlink()
        action = 'Would remove' if dry_run else 'Removed'
        print(f'dist: latest {latest}, published {published}. {action} {len(obsolete)} files ({size:,} bytes).')
    except (OSError, ValueError, TypeError, AttributeError, KeyError, zipfile.BadZipFile) as error:
        print(f'Warning: dist cleanup stopped: {error}', file=sys.stderr)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dry-run', action='store_true')
    clean_dist(dry_run=parser.parse_args().dry_run)
