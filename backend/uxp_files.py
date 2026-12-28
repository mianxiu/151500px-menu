"""Fixed UXP payload layouts shared by the freezer, manager and installer."""
from functools import lru_cache
from pathlib import Path
import re
import stat


LEGACY_FILES = ('manifest.json', 'main.js', 'labels.js')
MODULES = ('src/layer-context.js', 'src/search.js', 'src/core.js', 'src/labels-sort.js',
           'src/shape-gradient.js', 'src/shape-tool-style.js', 'src/clipboard.js', 'src/layer-view.js', 'src/tab-chrome.js', 'src/text.js', 'src/table.js', 'src/dimension.js',
           'src/arrangement.js', 'src/gradient-map-probe.js', 'src/interface-preferences.js', 'src/layer-read-diagnostics.js',
           'src/canvas-reference.js')
MODULE_DEPENDENCIES = {
    'src/search.js': ('src/layer-context.js',),
    'src/labels-sort.js': ('src/core.js',),
    'src/shape-gradient.js': ('src/core.js',),
    'src/shape-tool-style.js': ('src/core.js',),
    'src/clipboard.js': ('src/core.js',),
    'src/text.js': ('src/table.js',),
    'src/layer-read-diagnostics.js': ('src/layer-context.js', 'src/core.js'),
}
FILES = (*LEGACY_FILES, *MODULES)
OWNED = (*FILES, 'probe-config.js')


def check_module_paths(folder, *, observations=None):
    """Do not follow a linked module directory or overwrite a linked file."""
    folder = Path(folder)
    for path in (folder/'src', *(folder/name for name in MODULES)):
        try:
            entry = path.lstat()
        except FileNotFoundError:
            continue
        if stat.S_ISLNK(entry.st_mode) or getattr(entry, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError('插件模块路径不能包含链接：'+path.name)
        if not (stat.S_ISDIR(entry.st_mode) if path.name == 'src' else stat.S_ISREG(entry.st_mode)):
            raise ValueError('无效的插件模块路径：'+path.name)
        if observations is not None and path.name!='src':
            observations[path]=entry


@lru_cache(maxsize=24)
def _source_files(labels, stamp):
    # Existing 0.3.x installations have a standalone labels.js. A modular
    # driver declares its entry modules as top-level imports in this file.
    with labels.open('rb') as stream:
        required = {name.decode('ascii') for name in re.findall(rb"require\('\./(src/[a-z-]+\.js)'\)", stream.read(2048))}
    if required.difference(MODULES):
        raise ValueError('UXP 执行入口引用了未登记的模块')
    required.update(dependency for name in tuple(required) for dependency in MODULE_DEPENDENCIES.get(name, ()))
    return (*LEGACY_FILES, *(name for name in MODULES if name in required))


def source_files(folder, *, observations=None):
    folder = Path(folder)
    check_module_paths(folder,observations=observations)
    labels = folder/'labels.js'
    current = labels.stat()
    if observations is not None:observations[labels]=current
    return _source_files(labels, (current.st_mtime_ns, current.st_ctime_ns, current.st_size, current.st_ino))


def script_files(folder):
    return source_files(folder)[1:]


def module_extras(folder):
    check_module_paths(folder)
    folder = Path(folder)
    source = folder/'src'
    return [p.relative_to(folder).as_posix() for p in source.iterdir()
            if p.relative_to(folder).as_posix() not in MODULES] if source.exists() else []


def prune_module_directory(folder):
    source = Path(folder)/'src'
    if source.is_dir() and not any(source.iterdir()):
        source.rmdir()
