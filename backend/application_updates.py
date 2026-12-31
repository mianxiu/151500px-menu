"""Public GitHub Releases updates, separate from the legacy JSX updater.

Network and ZIP work runs off the event loop. Checking never downloads or
installs. Installation is explicitly requested and uses a separate process;
Photoshop operations are neither cancelled nor replayed.
"""
import asyncio
import ctypes
from ctypes import wintypes
from collections import deque
import copy
from concurrent.futures import FIRST_COMPLETED, Future, ThreadPoolExecutor, wait
from contextlib import nullcontext
from http.client import IncompleteRead
import hashlib
import json
import logging
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import socket
import ssl
import subprocess
import sys
import threading
import time
from urllib.error import HTTPError, URLError
from urllib.parse import urlsplit
from urllib.request import HTTPRedirectHandler, ProxyHandler, Request, build_opener, getproxies
import uuid
import zipfile

from .paths import system_dll_search
from .settings import atomic_json
from .version import APP_VERSION

REPO = 'mianxiu/151500px-menu'
API = 'https://api.github.com/repos/' + REPO + '/releases/latest'
API_TAG = 'https://api.github.com/repos/' + REPO + '/releases/tags/'
RELEASES = 'https://github.com/' + REPO + '/releases'
MANIFEST = RELEASES+'/latest/download/151500px-menu-update.json'
MIRRORS = (
    'https://gh-proxy.org/',
    'https://gh-proxy.com/',
)
TRUSTED_GITHUB_HOSTS = ('github.com', 'release-assets.githubusercontent.com', 'objects.githubusercontent.com')
OFFICIAL_HEAD_START = 1.0
STALL_CHECK_SECONDS = 5.0
STALL_MIN_BPS = 150 * 1024
MAX_DOWNLOAD = 128 * 1024 * 1024
CHECK_INTERVAL = 60
CHECK_RETRY_INTERVAL = 5 * 60
HASH = re.compile(r'[0-9a-f]{64}')


class RetiredAsset(Exception):
    """The official release endpoint no longer has this version."""


def _release_body(response, limit, too_large):
    # read(n) may silently return a short body when the connection drops.
    body=response.read(limit+1)
    if len(body)>limit:raise ValueError(too_large)
    length=getattr(response,'headers',{}).get('Content-Length')
    if length is not None and len(body)<int(length):
        raise IncompleteRead(body,int(length)-len(body))
    return body


def update_process_ids(target):
    """Identify the optional same-image bootloader without a WMI apartment."""
    from .process_integrity import parent_process_info
    import win32api
    import win32process
    ids = [os.getpid()]
    parent = parent_process_info(ids[0])
    if parent['pid'] and parent['name'].casefold() == target.name.casefold():
        handle = win32api.OpenProcess(0x1000, False, parent['pid'])
        try:
            if Path(win32process.GetModuleFileNameEx(handle, 0)).resolve() == target:
                ids.append(parent['pid'])
        finally:
            handle.Close()
    return ids


def version(value):
    if not isinstance(value, str) or not re.fullmatch(r'(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)', value):
        raise ValueError('发行版本号无效')
    parts = tuple(map(int, value.split('.')))
    if any(part > 65535 for part in parts):raise ValueError('发行版本号无效')
    return parts


def sha256(path):
    result = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for chunk in iter(lambda:stream.read(1024*1024), b''):result.update(chunk)
    return result.hexdigest()


def directory_sha256(root):
    root = Path(root)
    if not root.is_dir():
        raise ValueError('内部运行目录缺失')
    entries = sorted(item for item in root.rglob('*') if item.is_file())
    if not entries:
        raise ValueError('内部运行目录为空')
    digest = hashlib.sha256()
    for item in entries:
        rel = item.relative_to(root).as_posix()
        digest.update(rel.encode('utf-8'))
        digest.update(b'\0')
        digest.update(sha256(item).encode('ascii'))
        digest.update(b'\n')
    return digest.hexdigest()


def release_url(tag, name):
    return f'https://github.com/{REPO}/releases/download/{tag}/{name}'


class ReleaseRedirects(HTTPRedirectHandler):
    def __init__(self, extra_hosts=()):
        super().__init__()
        self.allowed_hosts = set(TRUSTED_GITHUB_HOSTS) | {h.lower() for h in extra_hosts if h}
        self.mirror_domains = tuple(h.lower() for h in extra_hosts if h)

    def _host_allowed(self, host):
        if host in self.allowed_hosts:
            return True
        return any(host.endswith('.' + domain) for domain in self.mirror_domains)

    def redirect_request(self, request, fp, code, msg, headers, newurl):
        parsed = urlsplit(newurl)
        host = (parsed.hostname or '').lower()
        if (parsed.scheme != 'https' or not self._host_allowed(host) or
            parsed.username or parsed.password or parsed.port not in (None,443)):
            raise ValueError('更新下载重定向地址不受信任')
        return super().redirect_request(request, fp, code, msg, headers, newurl)


def _parse_winhttp_proxy(raw_proxy):
    """Parse WinHTTP lpszProxy value into urllib ProxyHandler mapping."""
    if not raw_proxy:
        return None
    mapping = {}
    fallback = None
    for part in str(raw_proxy).replace(' ', ';').split(';'):
        item = part.strip()
        if not item or item.upper() in ('PROXY', 'HTTPS', 'HTTP', 'DIRECT'):
            continue
        if '=' in item:
            scheme, host = item.split('=', 1)
            scheme = scheme.strip().lower()
            host = host.strip()
            if scheme in ('http', 'https') and host:
                mapping[scheme] = host if '://' in host else 'http://' + host
        elif fallback is None:
            fallback = item if '://' in item else 'http://' + item
    if mapping:
        if 'https' not in mapping and 'http' in mapping:
            mapping['https'] = mapping['http']
        if 'http' not in mapping and 'https' in mapping:
            mapping['http'] = mapping['https']
        return mapping
    return {'http': fallback, 'https': fallback} if fallback else None


# Use c_void_p for WinHTTP-allocated LPWSTR pointers so GlobalFree receives
# the original native pointer without ctypes converting it to Python str.
class _IEProxyConfig(ctypes.Structure):
    _fields_ = [
        ('fAutoDetect', wintypes.BOOL),
        ('lpszAutoConfigUrl', ctypes.c_void_p),
        ('lpszProxy', ctypes.c_void_p),
        ('lpszProxyBypass', ctypes.c_void_p),
    ]

class _AutoProxyOptions(ctypes.Structure):
    _fields_ = [
        ('dwFlags', wintypes.DWORD),
        ('dwAutoDetectFlags', wintypes.DWORD),
        ('lpszAutoConfigUrl', wintypes.LPCWSTR),
        ('lpvReserved', ctypes.c_void_p),
        ('dwReserved', wintypes.DWORD),
        ('fAutoLogonIfChallenged', wintypes.BOOL),
    ]

class _ProxyInfo(ctypes.Structure):
    _fields_ = [
        ('dwAccessType', wintypes.DWORD),
        ('lpszProxy', ctypes.c_void_p),
        ('lpszProxyBypass', ctypes.c_void_p),
    ]


def _resolve_windows_pac_proxy(url):
    """Resolve Windows PAC (AutoConfigURL) proxy via WinHTTP when static proxies are unset."""
    if os.name != 'nt':
        return None
    try:
        winhttp = ctypes.windll.winhttp
        kernel32 = ctypes.windll.kernel32
        kernel32.GlobalFree.argtypes = [ctypes.c_void_p]
        kernel32.GlobalFree.restype = ctypes.c_void_p
        winhttp.WinHttpGetIEProxyConfigForCurrentUser.argtypes = [ctypes.POINTER(_IEProxyConfig)]
        winhttp.WinHttpGetIEProxyConfigForCurrentUser.restype = wintypes.BOOL
        winhttp.WinHttpOpen.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.LPCWSTR, wintypes.LPCWSTR, wintypes.DWORD]
        winhttp.WinHttpOpen.restype = ctypes.c_void_p
        winhttp.WinHttpGetProxyForUrl.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR, ctypes.POINTER(_AutoProxyOptions), ctypes.POINTER(_ProxyInfo)]
        winhttp.WinHttpGetProxyForUrl.restype = wintypes.BOOL
        winhttp.WinHttpCloseHandle.argtypes = [ctypes.c_void_p]
        winhttp.WinHttpCloseHandle.restype = wintypes.BOOL

        cfg = _IEProxyConfig()
        if not winhttp.WinHttpGetIEProxyConfigForCurrentUser(ctypes.byref(cfg)):
            return None
        try:
            pac_url = ctypes.wstring_at(cfg.lpszAutoConfigUrl) if cfg.lpszAutoConfigUrl else None
            if not pac_url and not cfg.fAutoDetect:
                return None
            session = winhttp.WinHttpOpen('PhotoshopMenu/1.0', 0, None, None, 0)
            if not session:
                return None
            try:
                opts = _AutoProxyOptions()
                if pac_url:
                    opts.dwFlags = 0x00000002  # WINHTTP_AUTOPROXY_CONFIG_URL
                    opts.lpszAutoConfigUrl = pac_url
                else:
                    opts.dwFlags = 0x00000001  # WINHTTP_AUTOPROXY_AUTO_DETECT
                    opts.dwAutoDetectFlags = 0x00000003
                info = _ProxyInfo()
                if not winhttp.WinHttpGetProxyForUrl(session, url, ctypes.byref(opts), ctypes.byref(info)):
                    return None
                try:
                    if info.dwAccessType != 3 or not info.lpszProxy:
                        return None
                    return _parse_winhttp_proxy(ctypes.wstring_at(info.lpszProxy))
                finally:
                    if info.lpszProxy:
                        kernel32.GlobalFree(info.lpszProxy)
                    if info.lpszProxyBypass:
                        kernel32.GlobalFree(info.lpszProxyBypass)
            finally:
                winhttp.WinHttpCloseHandle(session)
        finally:
            for ptr in (cfg.lpszAutoConfigUrl, cfg.lpszProxy, cfg.lpszProxyBypass):
                if ptr:
                    kernel32.GlobalFree(ptr)
    except Exception:
        return None


def opener(extra_hosts=(), target_url=None, bypass_proxy=False):
    # urllib uses the configured system/environment proxy (and Windows PAC when static
    # proxy is unset), never a bundled proxy or Git credential.
    handlers = []
    if bypass_proxy:
        handlers.append(ProxyHandler({}))
    elif not getproxies():
        pac = _resolve_windows_pac_proxy(target_url or API)
        if pac:
            handlers.append(ProxyHandler(pac))
    handlers.append(ReleaseRedirects(extra_hosts))
    return build_opener(*handlers)


def local_https_proxy():
    proxy = getproxies().get('https', '')
    try:
        host = urlsplit(proxy if '://' in proxy else '//' + proxy).hostname
    except ValueError:
        return False
    return host in ('127.0.0.1', 'localhost', '::1')


def has_configured_proxy(target_url=API):
    if getproxies():
        return True
    return bool(_resolve_windows_pac_proxy(target_url))


def close_unused_response(future):
    if not future.cancelled() and future.exception() is None:
        future.result()[0].close()


def mirror_url(mirror, target):
    base = mirror.rstrip('/') + '/'
    return base + target


def mirror_host(mirror):
    return (urlsplit(mirror).hostname or '').lower()


def update_error(error):
    """Actionable network messages; retain HTTPS/certificate verification."""
    reason=error.reason if isinstance(error,URLError) else error
    if isinstance(reason,ssl.SSLCertVerificationError):
        return 'GitHub HTTPS证书校验失败，请检查系统日期、Windows根证书及代理的证书配置'
    if isinstance(reason,ssl.SSLError) or 'SSL' in str(reason).upper():
        return 'GitHub HTTPS连接失败（SSL），请检查代理或网络拦截；也可从GitHub Releases手动下载'
    if isinstance(reason,(TimeoutError,socket.timeout)):
        return '连接GitHub超时，请检查网络及系统代理，稍后重试'
    if isinstance(reason,socket.gaierror):
        return '无法解析GitHub地址，请检查网络、DNS及系统代理'
    if isinstance(error,URLError) and not isinstance(error,HTTPError):
        return '无法连接GitHub，请检查网络及系统代理；也可从GitHub Releases手动下载'
    return str(error)[:600]


def select_release(data, current):
    if not isinstance(data, dict) or data.get('draft') is not False or data.get('prerelease') is not False:
        raise ValueError('只接受已发布的正式版本')
    tag = data.get('tag_name','')
    v = tag.removeprefix('v')
    version(v); version(current)
    if tag != 'v'+v or type(data.get('id')) is not int or data['id'] <= 0:
        raise ValueError('发行记录无效')
    name = '151500px-menu-Backend-'+v+'.zip'
    assets = data.get('assets')
    if not isinstance(assets,list):raise ValueError('发行附件无效')
    result = {'version':v,'tag':tag,'id':data['id'],'url':RELEASES+'/tag/'+tag,
              'available':version(v)>version(current), 'notes':str(data.get('body') or '')[:8000]}
    for key, filename, limit in (('asset',name,MAX_DOWNLOAD),('checksum',name+'.sha256',4096)):
        matches = [a for a in assets if isinstance(a,dict) and a.get('name')==filename]
        if len(matches)!=1:raise ValueError('正式版本缺少唯一的统一安装包或校验文件')
        item=matches[0]
        if (item.get('state')!='uploaded' or type(item.get('id')) is not int or item['id']<=0 or
            type(item.get('size')) is not int or not 0<item['size']<=limit or
            item.get('browser_download_url')!=release_url(tag,filename)):
            raise ValueError('发行附件身份或大小无效')
        digest=item.get('digest')
        if digest is not None and not re.fullmatch(r'sha256:[0-9a-f]{64}',digest):
            raise ValueError('发行附件摘要无效')
        result[key] = {'id':item['id'],'name':filename,'size':item['size'],
                       'url':item['browser_download_url'],'digest':digest}
    return result


def current_message(current, stable):
    if version(current) > version(stable):
        return '当前版本高于最新正式版'
    return '当前已是最新版本'


def parse_checksum(body, name):
    match = re.fullmatch(rb'([0-9a-fA-F]{64}) [ *]'+re.escape(name.encode('ascii'))+rb'\r?\n?', body)
    if not match:raise ValueError('SHA256 校验文件内容无效')
    return match[1].decode('ascii').lower()


def executable_version(path):
    import win32api
    info=win32api.GetFileVersionInfo(str(path),'\\')
    result=(info['FileVersionMS']>>16,info['FileVersionMS']&65535,info['FileVersionLS']>>16)
    if info['FileVersionLS']&65535:raise ValueError('应用版本资源无效')
    for table in info.get('Translation',[]) or win32api.GetFileVersionInfo(str(path),'\\VarFileInfo\\Translation'):
        prefix=f'\\StringFileInfo\\{table[0]:04x}{table[1]:04x}\\'
        if (win32api.GetFileVersionInfo(str(path),prefix+'OriginalFilename')=='151500px-menu.exe' and
            win32api.GetFileVersionInfo(str(path),prefix+'ProductName')=='151500px-menu'):
            return '.'.join(map(str,result))
    raise ValueError('安装包不是 151500px-menu 应用')


def unpack_package(package, folder, expected_version, expected_sha):
    """Validate all entries, extracting the verified app binary (and _internal for onedir); no ZIP-supplied installer."""
    if sha256(package)!=expected_sha:raise ValueError('统一安装包 SHA256 不匹配')
    folder_path=Path(folder).resolve()
    destination=folder_path/'151500px-menu.exe'
    internal_root=folder_path/'_internal'
    with zipfile.ZipFile(package) as bundle:
        entries=bundle.infolist();names=[item.filename for item in entries]
        if len(entries)>2000 or len(names)!=len({n.casefold() for n in names}) or sum(i.file_size for i in entries)>512*1024*1024:
            raise ValueError('安装包结构或解压大小无效')
        for item in entries:
            p=PurePosixPath(item.filename)
            if (not item.filename or chr(0) in item.orig_filename or chr(92) in item.orig_filename or ':' in item.filename or p.is_absolute() or
                '..' in p.parts or item.flag_bits&1 or (item.external_attr>>16)&0o170000==0o120000):
                raise ValueError('安装包包含不安全路径或文件')
        required={'151500px-menu.exe.sha256','151500px-menu-UXP-'+expected_version+'.zip'}
        if not required.issubset(names):
            raise ValueError('需要统一后台安装包，不能使用独立 UXP 或源码 ZIP')
        onedir='151500px-menu/151500px-menu.exe' in names and '151500px-menu.exe' not in names
        if onedir:
            exe_entry='151500px-menu/151500px-menu.exe'
            internal_entries=[item for item in entries if not item.is_dir() and item.filename.startswith('151500px-menu/_internal/')]
            if not internal_entries:
                raise ValueError('目录版安装包缺少 _internal 运行目录')
        elif '151500px-menu.exe' in names:
            exe_entry='151500px-menu.exe'
            internal_entries=[]
        else:
            raise ValueError('需要统一后台安装包，不能使用独立 UXP 或源码 ZIP')
        if not 0<bundle.getinfo(exe_entry).file_size<=MAX_DOWNLOAD:
            raise ValueError('应用大小无效')
        if bundle.getinfo('151500px-menu.exe.sha256').file_size>4096:raise ValueError('应用摘要文件过大')
        exe_sha=parse_checksum(bundle.read('151500px-menu.exe.sha256'),'151500px-menu.exe')
        internal_hashes=[]
        exe_digest=hashlib.sha256()
        try:
            with bundle.open(exe_entry) as source, destination.open('xb') as target:
                for chunk in iter(lambda:source.read(1024*1024), b''):
                    target.write(chunk)
                    exe_digest.update(chunk)
            if onedir:
                internal_root.mkdir(parents=True,exist_ok=False)
                for item in internal_entries:
                    rel=PurePosixPath(item.filename).relative_to('151500px-menu/_internal')
                    if not rel.parts or any(part in ('', '.', '..') for part in rel.parts):
                        raise ValueError('安装包包含不安全路径或文件')
                    dest=(internal_root.joinpath(*rel.parts)).resolve()
                    if not dest.is_relative_to(internal_root):
                        raise ValueError('安装包包含不安全路径或文件')
                    dest.parent.mkdir(parents=True,exist_ok=True)
                    file_digest=hashlib.sha256()
                    with bundle.open(item) as source, dest.open('xb') as target:
                        for chunk in iter(lambda:source.read(1024*1024), b''):
                            target.write(chunk)
                            file_digest.update(chunk)
                    internal_hashes.append((dest, dest.relative_to(internal_root).as_posix(), file_digest.hexdigest()))
        except Exception:
            destination.unlink(missing_ok=True)
            if internal_root.exists():shutil.rmtree(internal_root,ignore_errors=True)
            raise
    if exe_digest.hexdigest()!=exe_sha or executable_version(destination)!=expected_version:
        destination.unlink(missing_ok=True)
        if internal_root.exists():shutil.rmtree(internal_root,ignore_errors=True)
        raise ValueError('应用文件校验或版本不匹配')
    result={'version':expected_version,'sha256':exe_sha,'folder':str(folder_path)}
    if onedir:
        result['layout']='onedir'
        dir_digest=hashlib.sha256()
        for _, rel_posix, file_hex in sorted(internal_hashes, key=lambda entry: entry[0]):
            dir_digest.update(rel_posix.encode('utf-8'))
            dir_digest.update(b'\0')
            dir_digest.update(file_hex.encode('ascii'))
            dir_digest.update(b'\n')
        result['internal_sha256']=dir_digest.hexdigest()
    return result


class ApplicationUpdates:
    def __init__(self, runtime, current=APP_VERSION):
        self.runtime=Path(runtime).resolve();self.root=self.runtime/'application-updates'
        self.path=self.runtime/'application-update.json';self.current=current
        self.lock=threading.RLock();self.worker=None;self.schedule=None
        try:self.data=json.loads(self.path.read_text('utf-8'))
        except (OSError,ValueError):self.data={}
        if not isinstance(self.data,dict):self.data={}
        self.data.setdefault('auto_check',True)
        if type(self.data['auto_check']) is not bool:self.data['auto_check']=True
        for field in ('last_attempt','last_checked'):
            if type(self.data.get(field,0)) not in (int,float):self.data[field]=0
        if self.data.get('phase') in ('checking','downloading'):
            self.data.update(phase='error',message='上次检查或下载已中断，可重新操作；未安装更新')
        if self.data.get('phase')=='installing':
            self._recover_stuck_install()
        self.data.setdefault('phase','idle')
        self.data.setdefault('message','尚未检查 GitHub 正式版本')
        self.progress=0
        self.speed_bps=0
        self.download_source=''
        self.closing=threading.Event()
        self._automatic_read=None
        self.on_checked = None
        self.install_preparing = False

    def _helper_alive(self, job_folder):
        if os.name!='nt':return False
        try:
            from .clean_restart import _find_app_process_pids
            return bool(_find_app_process_pids(job_folder,exclude_pids=(os.getpid(),),allowed_names=('update-host.exe',)))
        except Exception:
            return False

    def _recover_stuck_install(self):
        job=self.data.get('job')
        job_folder=self.root/job if isinstance(job,str) and re.fullmatch(r'[0-9a-f]{32}',job) else None
        installation=None
        job_meta=None
        if job_folder:
            try:installation=json.loads((job_folder/'result.json').read_text('utf-8'))
            except (OSError,ValueError):pass
            try:job_meta=json.loads((job_folder/'job.json').read_text('utf-8'))
            except (OSError,ValueError):pass
        if isinstance(installation,dict) and installation.get('phase') in ('completed','rolled-back','error'):
            self.data['phase']=installation['phase']
            self.data['message']=installation.get('message') or self.data.get('message','')
            if installation.get('error'):self.data['error']=installation['error']
            if installation['phase']=='completed':self.data.pop('staged',None)
            return
        if isinstance(job_meta,dict) and job_meta.get('new_version')==self.current:
            self.data['phase']='completed'
            self.data['message']='应用更新完成，启动入口已就绪；UXP 安装状态请在插件管理中查看'
            self.data['error']=''
            self.data.pop('staged',None)
            return
        if job_folder and self._helper_alive(job_folder):
            return
        self.data['phase']='error'
        self.data['message']='上次自动重启安装未完成，可重新点击安装并重启后台'
        if not self.data.get('error'):
            self.data['error']='更新助手已退出且未返回完成结果，请检查更新记录或重试'

    def change(self, **fields):
        with self.lock:
            self.data.update(fields);atomic_json(self.path,self.data)

    def snapshot(self):
        with self.lock:result=copy.deepcopy(self.data)
        result.update(source=RELEASES,current=self.current,progress=self.progress,
                      speed_bps=self.speed_bps,download_source=self.download_source,
                      supported=os.name=='nt' and bool(getattr(sys,'frozen',False)))
        release=result.get('release')
        verified = None
        result['available_version'] = ''
        if release:
            try:
                verified = select_release(self._release_document(release), self.current)
                result['release'] = verified
                if verified['available']:
                    result['available_version'] = verified['version']
            except (ValueError, KeyError, TypeError):
                pass
        result['available'] = bool(result['available_version'])
        stage=result.get('staged')
        if stage:
            try:
                if not self.stage_folder(stage).is_dir():raise ValueError()
                staged_version = version(stage['version'])
                # A manual recheck must let users download a newer repair
                # release even if a previous installer failed before shutdown.
                if (staged_version <= version(self.current) or
                        result['available'] and staged_version < version(result['available_version'])):
                    result.pop('staged',None)
            except (ValueError,KeyError,TypeError):result.pop('staged',None)
        if result['phase']=='ready' and not result.get('staged') and result['available']:
            result.update(phase='error',message='已下载的文件不可用，请重新下载并校验')
        if verified and not result['available']:
            phase = result['phase']
            if phase in ('current', 'available') or (phase == 'ready' and not result.get('staged')):
                result.update(phase='current', message=current_message(self.current, verified['version']))
        job=result.get('job')
        if isinstance(job,str) and re.fullmatch(r'[0-9a-f]{32}',job):
            try:result['installation']=json.loads((self.root/job/'result.json').read_text('utf-8'))
            except (OSError,ValueError):pass
        if result.get('phase')=='installing' and result.get('installation',{}).get('phase') in ('completed','rolled-back','error'):
            result['phase']=result['installation']['phase'];result['message']=result['installation']['message']
        return result

    @staticmethod
    def _release_document(release):
        return {'id':release['id'],'tag_name':release['tag'],'draft':False,'prerelease':False,
                'body':release['notes'],'assets':[{'state':'uploaded','browser_download_url':a['url'],**a}
                                                  for a in (release['asset'],release['checksum'])]}

    def stage_folder(self, stage):
        folder=Path(stage['folder']).resolve()
        if folder.parent!=self.root or not re.fullmatch(r'[0-9a-f]{32}',folder.name):
            raise ValueError('更新暂存目录无效')
        if not HASH.fullmatch(stage['sha256']):raise ValueError('暂存摘要无效')
        if stage.get('layout')=='onedir':
            if not isinstance(stage.get('internal_sha256'),str) or not HASH.fullmatch(stage['internal_sha256']):
                raise ValueError('暂存内部目录摘要无效')
            if not (folder/'_internal').is_dir():raise ValueError('暂存内部目录缺失')
            if not (folder/'151500px-menu.exe').is_file():raise ValueError('暂存应用缺失')
        return folder

    def start(self, operation, *, automatic=False):
        if self.closing.is_set():raise RuntimeError('后台正在退出')
        if automatic and operation!='check':raise ValueError('仅允许自动检查版本')
        if self.worker and not self.worker.done():raise RuntimeError('正在检查或下载更新，请等待完成')
        if self.install_preparing or self.snapshot()['phase']=='installing':raise RuntimeError('应用更新正在安装')
        if automatic:
            with self.lock:
                previous={key:self.data[key] for key in ('phase','message')}
                previous['last_attempt']=self.data.get('last_attempt',0)
        self.change(phase='checking' if operation=='check' else 'downloading',message='正在检查 GitHub 正式版本' if operation=='check' else '正在下载统一安装包')
        self.progress=0
        self.speed_bps=0
        self.download_source=''
        async def work():
            try:
                if automatic:
                    if not self.closing.is_set():
                        await self._automatic_check()
                    if self.closing.is_set() and self.data.get('phase')=='checking':
                        self.change(**previous)
                else:
                    await asyncio.to_thread(self.check if operation=='check' else self.download)
            except Exception as error:
                if automatic and self.closing.is_set() and self.data.get('phase')=='checking':
                    self.change(**previous)
                    return
                self.speed_bps=0
                self.change(phase='error',message='更新检查或下载失败；当前应用未更改',error=update_error(error))
        self.worker=asyncio.create_task(work())
        return {'message':self.data['message']}

    async def _automatic_check(self):
        # urllib can block inside name resolution or a proxy. Only this metadata
        # read may outlive shutdown. The thread never writes state or calls UI.
        self.change(last_attempt=time.time())
        with self.lock:
            cache=copy.deepcopy(self.data)
        result=Future()
        def fetch():
            if not result.set_running_or_notify_cancel():
                return
            try:
                result.set_result(self._read_release(cache))
            except Exception as error:
                result.set_exception(error)
        pending=self._automatic_read=asyncio.wrap_future(result)
        try:
            threading.Thread(target=fetch,name='release-metadata',daemon=True).start()
            try:
                release,etag=await pending
            except asyncio.CancelledError:
                if not self.closing.is_set():
                    raise
                return
            if not self.closing.is_set():
                self._record_release(release,etag)
        finally:
            self._automatic_read=None

    def _open_url(self, req, timeout, extra_hosts=(), *, direct=False):
        if direct:
            return opener(target_url=req.full_url, bypass_proxy=True).open(req, timeout=timeout)
        if not extra_hosts:
            return opener(target_url=req.full_url).open(req, timeout=timeout)
        return opener(extra_hosts, req.full_url, bypass_proxy=bool(getproxies())).open(req, timeout=timeout)

    def _fetch_manifest_release(self):
        headers={'User-Agent':'PhotoshopMenu/'+self.current,'Accept':'application/json'}
        candidates=[(MANIFEST, (), False)]
        if local_https_proxy():
            candidates.append((MANIFEST, (), True))
        candidates += [(mirror_url(m, MANIFEST), (mirror_host(m),), False) for m in MIRRORS]
        last_error=None
        for url, hosts, direct in candidates:
            if self.closing.is_set():raise RuntimeError('后台正在退出')
            try:
                with self._open_url(Request(url,headers=headers), timeout=12 if not hosts else 10,
                                    extra_hosts=hosts, direct=direct) as response:
                    body=_release_body(response,65536,'更新清单过大')
                    release=select_release(json.loads(body),self.current)
                    release['official_metadata']=not hosts
                    return release
            except (URLError, HTTPError, TimeoutError, OSError, IncompleteRead) as error:
                if isinstance(error, HTTPError):
                    error.close()
                last_error=error
                continue
            except Exception:
                # Reject tampered/invalid manifest from official source immediately;
                # only continue if an untrusted mirror returned bad JSON.
                if not hosts:
                    raise
                last_error=ValueError('镜像更新清单校验失败')
                continue
        raise last_error or RuntimeError('无法读取更新清单')

    def _fetch_official_api_release(self, url, headers):
        routes = (False, True) if local_https_proxy() else (False,)
        last_error = None
        for direct in routes:
            if self.closing.is_set():raise RuntimeError('后台正在退出')
            try:
                with self._open_url(Request(url, headers=headers), timeout=10 if direct else 12,
                                    extra_hosts=(), direct=direct) as response:
                    body = _release_body(response, 1024 * 1024, '发行记录过大')
                    release = select_release(json.loads(body), self.current)
                    release['official_metadata'] = True
                    return release, response.headers.get('ETag', '')
            except HTTPError:
                raise
            except (URLError, TimeoutError, OSError, IncompleteRead) as error:
                last_error = error
        raise last_error

    def check(self, *, refresh=False):
        self.change(last_attempt=time.time())
        with self.lock:
            cache=copy.deepcopy(self.data)
        self._record_release(*self._read_release(cache,refresh))

    def _read_release(self, cache, refresh=False):
        refresh = refresh or cache.get('checked_for',self.current) != self.current
        headers={'User-Agent':'PhotoshopMenu/'+self.current,'Accept':'application/vnd.github+json','X-GitHub-Api-Version':'2022-11-28'}
        if refresh:headers['Cache-Control']='no-cache'
        elif cache.get('etag') and cache.get('release'):headers['If-None-Match']=cache['etag']
        try:
            release, etag = self._fetch_official_api_release(API, headers)
        except HTTPError as error:
            if self.closing.is_set():raise
            if error.code==304 and not refresh and cache.get('release'):
                release=select_release(self._release_document(cache['release']),self.current);etag=cache.get('etag','')
                release['official_metadata']=cache['release'].get('official_metadata') is True
            elif error.code in (403,429,500,502,503,504):
                # This small public Release asset does not use the REST API.
                # Validate the same repo/version/asset identities as API data.
                try:
                    release=self._fetch_manifest_release();etag=''
                except Exception as fallback:
                    detail=update_error(fallback)
                    raise RuntimeError(f'GitHub API 请求失败（{error.code}），Release 备用清单也未能读取：'+detail) from None
            else:raise
        except (URLError, TimeoutError, OSError, IncompleteRead) as primary_error:
            if self.closing.is_set():raise
            try:
                release=self._fetch_manifest_release();etag=''
            except Exception:
                raise primary_error from None
        return release,etag

    def _record_release(self, release, etag):
        available = release['available']
        message = '发现新版，可以下载更新' if available else current_message(self.current, release['version'])
        self.change(release=release,etag=etag,last_checked=time.time(),checked_for=self.current,phase='available' if available else 'current',
                    message=message,error='')
        if self.on_checked:
            self.on_checked(release['version'] if release['available'] else '')

    def _asset_stream(self, url, headers, hosts, timeout, label):
        # Only a public release asset may take the alternate route. Never
        # forward credentials, a signed redirect URL or a mirror's headers.
        def connect(direct):
            request = Request(url, headers=headers)
            response = self._open_url(request, timeout=timeout, extra_hosts=hosts, direct=direct)
            try:
                if self.closing.is_set():
                    raise RuntimeError('后台正在退出，下载已停止；当前应用未更改')
                started = time.monotonic()
                first = getattr(response, 'read1', response.read)(64 * 1024)
                if not first:raise IncompleteRead(b'')
                return response, first, 'GitHub 直连' if direct else label, started
            except BaseException:
                response.close()
                raise

        if hosts or not url.startswith(RELEASES + '/download/') or not local_https_proxy():
            return connect(False)

        # The loser never touches files or progress. Do not block a fast
        # download on its socket timeout, even when both replies arrive at once.
        pool = ThreadPoolExecutor(max_workers=2, thread_name_prefix='update-read')
        pending = set()
        retired = None
        try:
            pending.add(pool.submit(connect, False))
            alternate = False
            while pending:
                done, _ = wait(pending, timeout=None if alternate else OFFICIAL_HEAD_START,
                               return_when=FIRST_COMPLETED)
                for future in done:
                    pending.remove(future)
                    try:
                        return future.result()
                    except (URLError, OSError, IncompleteRead) as error:
                        if isinstance(error, HTTPError):
                            error.close()
                            if error.code in (404, 410):
                                retired = error
                        if alternate and not pending:
                            # A later timeout on the other route must not hide
                            # the official response. A valid stream still wins.
                            if retired is not None:
                                raise retired
                            raise
                if not alternate:
                    if self.closing.is_set():
                        raise RuntimeError('后台正在退出，下载已停止；当前应用未更改')
                    pending.add(pool.submit(connect, True))
                    alternate = True
        finally:
            for future in pending:
                future.add_done_callback(close_unused_response)
            pool.shutdown(wait=False, cancel_futures=True)

    def _fetch_once(self, url, item, destination, extra_hosts, label, allow_stall_switch):
        with (Path(destination).open('xb') if destination else nullcontext()) as file:
            try:
                return self._transfer(url, item, file, extra_hosts, label, allow_stall_switch)
            except HTTPError as error:
                error.close()
                if not extra_hosts and url.startswith(RELEASES+'/download/') and error.code in (404,410):
                    raise RetiredAsset('指定版本的官方附件已下架') from error
                raise

    def _transfer(self, url, item, file, extra_hosts, label, allow_stall_switch):
        headers={'User-Agent':'PhotoshopMenu/'+self.current,'Accept':'application/octet-stream',
                 'Accept-Encoding':'identity'}
        size=item['size']
        total=file.tell() if file else 0
        if total:
            headers['Range']=f'bytes={total}-'
        if self.closing.is_set():
            raise RuntimeError('后台正在退出，下载已停止；当前应用未更改')
        if file:
            self.download_source=label
            self.progress=min(99,round(100*total/size))
            self.speed_bps=0
            self.change(phase='downloading',message=f'正在连接更新源（{label}）')
        response,chunk,source,started=self._asset_stream(url,headers,extra_hosts,12 if allow_stall_switch else 30,label)
        with response:
            status=getattr(response,'status',200)
            if status==206:
                if not total or response.headers.get('Content-Range')!=f'bytes {total}-{size-1}/{size}':
                    raise ValueError('更新包续传位置与发行附件不符')
            elif status!=200:
                raise ValueError('更新包响应状态异常')
            elif total:
                # A server that ignored Range sent the full file instead.
                file.seek(0)
                file.truncate()
                total=0
            if file:
                self.download_source=source
                self.progress=min(99,round(100*total/size))
                self.change(phase='downloading',message=f'正在{"续传" if total else "下载"}更新包（{source}）')
            chunks=[]
            digest=hashlib.sha256()
            if total:
                file.seek(0)
                while block:=file.read(256*1024):
                    digest.update(block)
            samples=deque([(started,total)])
            read=getattr(response,'read1',response.read)
            max_elapsed=600 if allow_stall_switch else 1800
            while chunk:
                if self.closing.is_set():raise RuntimeError('后台正在退出，下载已停止；当前应用未更改')
                now=time.monotonic()
                if now-started>max_elapsed:raise TimeoutError('下载超时，可重新下载；当前应用未更改')
                total+=len(chunk)
                if total>size:raise ValueError('下载内容超过发行附件大小')
                digest.update(chunk)
                if file:
                    file.write(chunk)
                    self.progress=min(99,round(100*total/size))
                    if now-samples[-1][0]>=0.15:samples.append((now,total))
                    while len(samples)>1 and now-samples[1][0]>=STALL_CHECK_SECONDS:
                        samples.popleft()
                    elapsed=now-samples[0][0]
                    if elapsed>=0.15:
                        self.speed_bps=int((total-samples[0][1])/elapsed)
                    if (allow_stall_switch and size>=1024*1024 and
                            elapsed>=STALL_CHECK_SECONDS and total<size*0.5 and self.speed_bps<STALL_MIN_BPS):
                        raise TimeoutError(f'{source} 下载过慢，切换线路')
                else:
                    chunks.append(chunk)
                chunk=read(64*1024)
        if total!=size:
            raise IncompleteRead(b'', size-total)
        if item.get('digest') and item['digest']!='sha256:'+digest.hexdigest():raise ValueError('发行附件 SHA256 不匹配')
        return b''.join(chunks) if not file else digest.hexdigest()

    def fetch(self, item, destination=None, *, mirror_first=False):
        candidates=[('GitHub 官方源', item['url'], ())] + [
            (f'镜像 {mirror_host(m)}', mirror_url(m, item['url']), (mirror_host(m),)) for m in MIRRORS
        ]
        # A slow but usable official stream can outlive every mirror. Give
        # the original URL one last attempt without switching on low speed.
        # Never follow a rejected redirect or accept a mirror as a trust root.
        if MIRRORS and item.get('digest'):
            if mirror_first:
                candidates.append(candidates.pop(0))
            else:
                candidates.append(candidates[0])
        path=Path(destination) if destination else None
        output=path.open('xb+') if path else nullcontext()
        try:
            with output as file:
                retry=True
                slow_mirror=None
                slow_mirror_bps=-1
                slow_mirror_retry=True
                while candidates:
                    label,url,hosts=candidates.pop(0)
                    offset=file.tell() if file else 0
                    try:
                        allow_switch = bool(candidates) or (
                            mirror_first and not hosts and slow_mirror is not None and slow_mirror_retry
                        )
                        return self._transfer(url,item,file,hosts,label,allow_switch)
                    except (URLError, OSError, IncompleteRead) as error:
                        if isinstance(error,HTTPError):error.close()
                        if not hosts and isinstance(error,HTTPError) and error.code in (404,410):
                            raise RetiredAsset('指定版本的官方附件已下架') from error
                        if (hosts and file and item.get('digest') and
                                offset < file.tell() < item['size'] and
                                not isinstance(error, HTTPError)):
                            bps = self.speed_bps if isinstance(error, TimeoutError) else 0
                            if slow_mirror is None or bps > slow_mirror_bps:
                                slow_mirror = (label, url, hosts)
                                slow_mirror_bps = bps
                        if (not candidates and mirror_first and not hosts and retry and file and
                                item.get('digest') and offset<file.tell()<item['size'] and
                                isinstance(error,(IncompleteRead,ConnectionError,TimeoutError)) and not self.closing.is_set()):
                            candidates.append((label,url,hosts))
                            retry=False
                            continue
                        if (not candidates and mirror_first and not hosts and slow_mirror is not None and
                                slow_mirror_retry and file and item.get('digest') and not self.closing.is_set()):
                            candidates.append(slow_mirror)
                            slow_mirror_retry=False
                            continue
                        if not candidates and isinstance(error,IncompleteRead):
                            raise ValueError('下载不完整') from error
                        if self.closing.is_set() or not candidates:raise
                        if isinstance(error,OSError) and not isinstance(error,(URLError,TimeoutError,ConnectionError,socket.gaierror,ssl.SSLError)):
                            raise
                        # Keep a partial package only when an independently
                        # verified digest pins every byte of the final result.
                        if file and 0<file.tell()<item['size'] and item.get('digest'):
                            if not hosts and retry and not isinstance(error,HTTPError):
                                candidates.insert(0,(label,url,hosts))
                                retry=False
                            continue
                    except ValueError:
                        # Never hide an official integrity failure behind a mirror.
                        if not hosts or not candidates:raise
                        # A refused redirect or invalid Content-Range fails
                        # before writing. Preserve only an unchanged prefix.
                        if file and item.get('digest') and 0<offset<item['size'] and file.tell()==offset:
                            continue
                    if file:
                        file.seek(0)
                        file.truncate()
        except BaseException:
            if path:path.unlink(missing_ok=True)
            raise

    def download(self):
        # Releases are pruned after publication. Never mix the old SHA file
        # and a newly published ZIP, even if one transfer already completed.
        previous=self.data.get('release') or {}
        try:
            return self._download_release()
        except RetiredAsset:
            if self.closing.is_set():raise
            self.check(refresh=True)
            fresh=self.data.get('release') or {}
            if (not fresh.get('official_metadata') or not fresh.get('available') or
                    version(fresh['version'])<=version(previous['version'])):
                raise RuntimeError('旧版附件已下架，尚未确认更高版本的官方安装包，请重新检查更新') from None
            self.progress=self.speed_bps=0
            self.change(phase='downloading',message='已获取新的正式版本，正在重新下载并校验')
            return self._download_release()

    def _verify_release_via_api(self, release):
        headers = {'User-Agent': 'PhotoshopMenu/' + self.current,
                   'Accept': 'application/vnd.github+json',
                   'X-GitHub-Api-Version': '2022-11-28'}
        verified, _ = self._fetch_official_api_release(API_TAG + release['tag'], headers)
        if (verified['tag'] != release['tag'] or
                verified['asset']['name'] != release['asset']['name'] or
                verified['asset']['size'] != release['asset']['size'] or
                verified['checksum']['name'] != release['checksum']['name'] or
                verified['checksum']['size'] != release['checksum']['size']):
            raise ValueError('官方 API 发行记录与镜像清单不一致')
        return verified

    def _download_release(self):
        cached=copy.deepcopy(self.data.get('release'))
        if not cached:raise ValueError('请先检查应用更新')
        release=select_release(self._release_document(cached),self.current)
        if not release['available']:raise ValueError('没有更高版本的正式更新')
        # A mirror may carry bytes, but cannot vouch for its own checksum.
        # Older persisted release records have no provenance either.
        checksum,asset=release['checksum'],release['asset']
        official=cached.get('official_metadata') is True
        mirror_first=not has_configured_proxy(asset['url'])

        def verified_checksum():
            nonlocal official, checksum, asset
            if official and (asset['digest'] or checksum['digest']):
                body=self.fetch(checksum,mirror_first=mirror_first)
            else:
                try:
                    body=self._fetch_once(checksum['url'],checksum,None,(),'GitHub',False)
                except (URLError, OSError, IncompleteRead) as primary_error:
                    if isinstance(primary_error, HTTPError):
                        raise
                    try:
                        confirmed = self._verify_release_via_api(release)
                    except Exception:
                        raise primary_error from None
                    if not (confirmed['asset']['digest'] or confirmed['checksum']['digest']):
                        raise primary_error from None
                    official = True
                    checksum = confirmed['checksum']
                    asset = confirmed['asset']
                    body = self.fetch(checksum, mirror_first=mirror_first)
            expected=parse_checksum(body,asset['name'])
            if asset['digest'] and asset['digest']!='sha256:'+expected:
                raise ValueError('发行摘要与 SHA256 文件不一致')
            return expected

        folder=self.root/uuid.uuid4().hex;folder.mkdir(parents=True)
        package=folder/'package.zip'
        try:
            if official and asset['digest']:
                # The official package hash already pins the download. Both
                # checks must still finish successfully before any extraction.
                with ThreadPoolExecutor(max_workers=1,thread_name_prefix='update-checksum') as pool:
                    check=pool.submit(verified_checksum)
                    actual=self.fetch(asset,package,mirror_first=mirror_first)
                    expected=check.result()
            else:
                expected=verified_checksum()
                actual=self.fetch({**asset,'digest':'sha256:'+expected},package,mirror_first=mirror_first)
            if actual!=expected:raise ValueError('统一安装包 SHA256 不匹配')
            if self.closing.is_set():raise RuntimeError('后台正在退出，下载已停止；当前应用未更改')
            self.progress=100
            self.speed_bps=0
            self.change(phase='downloading',message='下载完成，正在解压并校验文件…')
            staged=unpack_package(package,folder,release['version'],expected)
            atomic_json(folder/'verified.json',staged)
            self.change(staged=staged,phase='ready',message='更新包已下载并校验，空闲时可安装并重启后台',error='')
        except Exception:
            self.speed_bps=0
            # Only files created in this unique stage; retain other stages/backups.
            for name in ('package.zip','151500px-menu.exe'):(folder/name).unlink(missing_ok=True)
            if (folder/'_internal').exists():shutil.rmtree(folder/'_internal',ignore_errors=True)
            try:folder.rmdir()
            except OSError:pass
            raise

    def set_auto(self, enabled):
        if type(enabled) is not bool:raise ValueError('自动检查设置必须为布尔值')
        self.change(auto_check=enabled)
        return {'message':'自动检查设置已保存'}

    def check_due(self, now):
        return self._check_delay(now) == 0

    def _check_delay(self, now):
        # None means automatic checks are paused. Keep manual work and a
        # verified package waiting for installation out of the polling loop.
        if (not self.data.get('auto_check') or self.install_preparing or self.closing.is_set()
                or self.worker and not self.worker.done()):
            return None
        state = self.snapshot()
        if state['phase']=='installing' or state.get('staged'):
            return None
        last = state.get('last_attempt',0)
        checked = state.get('last_checked',0)
        if not last or last>now or checked>now:
            return 0
        if last<=checked and state.get('checked_for') != self.current:
            return 0
        # Time successful checks from completion and failures from the last
        # attempt, including when the installed build predates publication.
        interval = CHECK_RETRY_INTERVAL if last > checked else CHECK_INTERVAL
        return max(0, max(last, checked) + interval - now)

    async def periodic(self):
        while not self.closing.is_set():
            delay = 60
            try:
                remaining = self._check_delay(time.time())
                if remaining == 0:
                    self.start('check',automatic=True)
                elif remaining is not None:
                    # Don't round a check that took a few seconds up to the
                    # next full minute. Revisit sleep/resume within a minute.
                    delay = min(delay, remaining)
            except Exception:
                # A transient state-file error must not end all future checks.
                logging.exception('Could not schedule automatic release check')
            await asyncio.sleep(delay)

    async def close(self):
        self.closing.set()
        if self._automatic_read is not None:self._automatic_read.cancel()
        if self.schedule:self.schedule.cancel();await asyncio.gather(self.schedule,return_exceptions=True)
        if self.worker:await asyncio.gather(self.worker,return_exceptions=True)

    async def prepare_install(self, port, headless, no_desktop, open_control=False):
        if os.name!='nt' or not getattr(sys,'frozen',False):raise RuntimeError('应用更新安装仅支持打包后的 Windows EXE')
        if self.worker and not self.worker.done():raise RuntimeError('请等待检查或下载完成')
        if self.install_preparing or self.snapshot()['phase']=='installing':raise RuntimeError('应用更新正在安装')
        self.install_preparing=True
        try:
            return await self._prepare_install(port,headless,no_desktop,open_control=open_control)
        finally:
            self.install_preparing=False

    async def _prepare_install(self, port, headless, no_desktop, open_control=False):
        staged=self.snapshot().get('staged')
        if not staged:raise ValueError('请先下载并校验更高版本更新')
        is_onedir=staged.get('layout')=='onedir'
        try:
            stage_folder=self.stage_folder(staged);source=stage_folder/'151500px-menu.exe'
            if sha256(source)!=staged['sha256'] or executable_version(source)!=staged['version']:
                raise ValueError('暂存应用已改变，请重新下载')
            if is_onedir and await asyncio.to_thread(directory_sha256,stage_folder/'_internal')!=staged['internal_sha256']:
                raise ValueError('暂存运行目录已改变，请重新下载')
        except (FileNotFoundError,ValueError) as error:
            # Retain the files for diagnostics but release the install-only UI.
            self.change(phase='error',staged=None,message='安装前校验失败，请重新下载并校验',error=str(error))
            raise
        target=Path(sys.executable).resolve()
        if target.name not in ('151500px-menu.exe', 'PhotoshopMenu.exe') or target.is_relative_to(self.root):raise ValueError('实际运行入口不适合自动更新')
        ids=await asyncio.to_thread(update_process_ids,target)
        # A new job per attempt prevents a stale ready/result file from an
        # earlier cancelled helper causing shutdown without a live updater.
        folder=self.root/uuid.uuid4().hex;folder.mkdir()
        await asyncio.to_thread(shutil.copy2,source,folder/'151500px-menu.exe')
        helper=folder/'update-host.exe'
        # The verified new release supplies the helper as well. Keep the
        # --apply-update schema backward-compatible in subsequent releases.
        await asyncio.to_thread(shutil.copy2,source,helper)
        if is_onedir:
            await asyncio.to_thread(shutil.copytree,stage_folder/'_internal',folder/'_internal')
        job={'schema':1,'id':folder.name,'runtime':str(self.runtime),'target':str(target),
             'old_sha256':sha256(target),'old_version':self.current,'new_sha256':staged['sha256'],
             'new_version':staged['version'],'pids':ids,'port':port,'headless':headless,'no_desktop':no_desktop,
             'open_control':bool(open_control)}
        if is_onedir:
            job['layout']='onedir'
            job['internal_sha256']=staged['internal_sha256']
        atomic_json(folder/'job.json',job)
        clean_env={k:v for k,v in os.environ.items() if k!='_MEIPASS2' and not k.startswith('_PYI_')}
        clean_env['PYINSTALLER_RESET_ENVIRONMENT']='1'
        stderr_path=folder/'helper-stderr.log'
        with system_dll_search(), stderr_path.open('wb') as stderr_file:
            process=subprocess.Popen([str(helper),'--apply-update',str(folder/'job.json')],cwd=str(folder),
                                     stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=stderr_file,
                                     env=clean_env,creationflags=subprocess.CREATE_NO_WINDOW)
        for _ in range(600):
            if (folder/'helper-ready.json').exists():
                ready=json.loads((folder/'helper-ready.json').read_text('utf-8'))
                if ready.get('id')==folder.name and ready.get('ready') is True:
                    self.change(phase='installing',job=folder.name,message='正在正常退出后台，安装后自动重新连接',error='')
                    return {'message':'正在正常退出后台，安装后自动重新连接'}
                raise RuntimeError(ready.get('error','更新助手未就绪'))
            if process.poll() is not None:
                detail=''
                for candidate in (folder/'helper-ready.json', folder/'result.json'):
                    try:
                        payload=json.loads(candidate.read_text('utf-8'))
                        detail=payload.get('error') or payload.get('message') or ''
                        if detail:break
                    except (OSError,ValueError):pass
                if not detail:
                    try:detail=stderr_path.read_text('utf-8',errors='replace').strip()[:240]
                    except OSError:pass
                if detail:
                    raise RuntimeError(f'更新助手启动失败（{detail}）；当前服务保持运行')
                raise RuntimeError('更新助手启动失败；当前服务保持运行')
            await asyncio.sleep(.05)
        # Helper has a bounded wait and never replaces an active process.
        raise RuntimeError('更新助手启动超时；当前服务保持运行')
