import asyncio
import copy
import hashlib
import io
import json
from pathlib import Path
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest.mock import patch, AsyncMock, Mock
import uuid
import zipfile

from backend.application_updates import (ApplicationUpdates, API, ReleaseRedirects,
    directory_sha256, release_url, select_release, parse_checksum, unpack_package, sha256)
from backend.update_helper import validate_job, replace, replace_directory, update_receipt, health_matches, wait_processes
from backend.settings import atomic_json
from urllib.request import Request


def release(v='0.4.120'):
    name='151500px-menu-Backend-'+v+'.zip';tag='v'+v
    return {'id':41,'tag_name':tag,'draft':False,'prerelease':False,'body':'Changes',
            'assets':[{'id':n,'name':f,'state':'uploaded','size':size,
                       'browser_download_url':release_url(tag,f),'digest':None}
                      for n,f,size in ((1,name,100),(2,name+'.sha256',100))]}


class UpdateValidationTests(unittest.TestCase):
    def test_five_minute_check_uses_running_version_and_retries_failed_checks(self):
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.120')
            record=select_release(release(),updater.current)
            updater.change(release=record,last_checked=1001,last_attempt=1000,phase='current')
            self.assertTrue(updater.check_due(1010))
            updater.change(checked_for=updater.current)
            self.assertFalse(updater.check_due(1010))
            self.assertFalse(updater.check_due(1001+299))
            self.assertTrue(updater.check_due(1001+300))
            updater.change(last_attempt=1200,phase='error')
            self.assertFalse(updater.check_due(1200+299))
            self.assertTrue(updater.check_due(1200+300))
            updater.change(phase='installing')
            self.assertFalse(updater.check_due(2100))
            updater.change(phase='current',auto_check=False)
            self.assertFalse(updater.check_due(100000))
            updater.change(auto_check=True)
            upgraded=ApplicationUpdates(directory,'0.4.121')
            upgraded.change(last_checked=1201,checked_for='0.4.120')
            self.assertTrue(upgraded.check_due(1202))
            upgraded.change(checked_for=upgraded.current)
            self.assertFalse(upgraded.check_due(1202))
            self.assertTrue(upgraded.check_due(1201+300))
            self.assertTrue(upgraded.check_due(1199))

    def test_retired_zip_refreshes_once_without_reusing_checksum_or_etag(self):
        from urllib.error import HTTPError
        import backend.application_updates as updates
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            old=select_release(release(),updater.current)
            updater.change(release={**old,'official_metadata':True},etag='stale')
            data=release('0.4.121')
            stream=io.BytesIO(json.dumps(data).encode());stream.headers={}
            requests=[]
            def transfer(url,item,file,*args):
                requests.append(item['name'])
                digest=hashlib.sha256(b'zip').hexdigest()
                if file is None:
                    return (digest+'  '+item['name'][:-7]+'\n').encode()
                if item['name']==old['asset']['name']:
                    raise HTTPError(url,404,'gone',{},None)
                file.write(b'zip')
                return digest
            with patch('backend.application_updates.has_configured_proxy',return_value=False), \
                 patch('backend.application_updates.local_https_proxy',return_value=False), \
                 patch.object(updater,'_open_url',return_value=stream) as read, \
                 patch.object(updater,'_transfer',side_effect=transfer), \
                 patch.object(updates,'unpack_package',return_value={'version':'0.4.121'}) as unpack:
                updater.download()
            self.assertEqual(read.call_count,1)
            self.assertFalse(read.call_args.args[0].has_header('If-none-match'))
            self.assertEqual(unpack.call_args.args[2],'0.4.121')
            expected=[item['name'] for rel in (release(),data) for item in rel['assets'][::-1]]
            # Mirror 404s alone cannot retire a release. Confirm at GitHub.
            self.assertEqual(requests,expected[:1]+[expected[1]]*len(updates.MIRRORS)+expected[1:])

    def test_bootloader_pid_requires_same_executable(self):
        import backend.application_updates as updates
        target=Path('151500px-menu.exe').resolve()
        handle=Mock()
        with patch('backend.process_integrity.parent_process_info',return_value={'pid':777,'name':target.name}), \
             patch('win32api.OpenProcess',return_value=handle), \
             patch('win32process.GetModuleFileNameEx',return_value=str(target)) as path:
            self.assertEqual(updates.update_process_ids(target),[updates.os.getpid(),777])
            path.return_value=str(target.parent/'elsewhere'/target.name)
            self.assertEqual(updates.update_process_ids(target),[updates.os.getpid()])
            self.assertEqual(handle.Close.call_count,2)

    def test_slow_stream_switches_at_five_seconds_with_current_chunk_timing(self):
        ticks=[0]
        class SlowStream(io.BytesIO):
            def read1(self,n):
                chunk=super().read(n)
                ticks[0]+=len(chunk)/65536
                return chunk
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory)
            item={'size':2*1024*1024,'url':API}
            with patch.object(updater,'_open_url',return_value=SlowStream(bytes(item['size']))),\
                    patch('backend.application_updates.time',SimpleNamespace(monotonic=lambda:ticks[0])):
                with self.assertRaisesRegex(TimeoutError,'下载过慢'):
                    updater._fetch_once(API,item,Path(directory)/'pkg.zip',(),'test',True)
            self.assertEqual(ticks[0],5)
            self.assertEqual(updater.speed_bps,65536)

    def test_retired_official_asset_is_not_masked_by_a_direct_timeout(self):
        from urllib.error import HTTPError
        from backend.application_updates import RetiredAsset
        url=release_url('v0.4.120','file.zip')
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory)
            def opening(req,*,timeout,extra_hosts,direct):
                self.assertFalse(extra_hosts)
                if direct:raise TimeoutError()
                raise HTTPError(url,410,'gone',{},None)
            with patch('backend.application_updates.local_https_proxy',return_value=True), \
                 patch.object(updater,'_open_url',side_effect=opening):
                with self.assertRaises(RetiredAsset):
                    updater.fetch({'url':url,'size':10})

    def test_official_asset_race_starts_late_and_closes_unused_response(self):
        from threading import Event
        body=b'official-zip'
        item={'url':release_url('v0.4.120','file.zip'),'size':len(body),
              'digest':'sha256:'+hashlib.sha256(body).hexdigest()}
        for slow in (False,True):
            with self.subTest(slow=slow), tempfile.TemporaryDirectory() as directory:
                updater=ApplicationUpdates(directory)
                release_first=Event();closed=Event();attempts=[]
                class First(io.BytesIO):
                    def read1(self,n):
                        if slow:release_first.wait(3)
                        return super().read(n)
                    def close(self):
                        super().close();closed.set()
                def opening(req,*,timeout,extra_hosts,direct):
                    attempts.append((req.full_url,direct))
                    self.assertEqual(extra_hosts,())
                    return io.BytesIO(body) if direct else First(body)
                path=Path(directory)/'package.zip'
                with patch('backend.application_updates.local_https_proxy',return_value=True), \
                     patch('backend.application_updates.OFFICIAL_HEAD_START',.06), \
                     patch.object(updater,'_open_url',side_effect=opening):
                    try:
                        self.assertEqual(updater.fetch(item,path),item['digest'][7:])
                        self.assertEqual(attempts,[(item['url'],False)]+([(item['url'],True)] if slow else []))
                        if slow:self.assertFalse(closed.is_set())
                    finally:release_first.set()
                    self.assertTrue(closed.wait(2))
                    self.assertEqual(path.read_bytes(),body)

    def test_dual_route_does_not_trust_a_mirror_checksum(self):
        from backend.application_updates import API_TAG
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            cached=select_release(release(),updater.current)
            updater.change(release=cached)
            with patch('backend.application_updates.local_https_proxy',return_value=True), \
                 patch.object(updater,'_open_url',side_effect=TimeoutError) as calls:
                with self.assertRaises(TimeoutError):updater.download()
            self.assertEqual([(c.args[0].full_url,c.kwargs['extra_hosts'],c.kwargs['direct']) for c in calls.call_args_list],
                [(cached['checksum']['url'],(),False),(cached['checksum']['url'],(),True),
                 (API_TAG+cached['tag'],(),False),(API_TAG+cached['tag'],(),True)])
            self.assertNotIn('staged',updater.data)

    def test_resume_requires_exact_range_and_digest_or_restarts_full(self):
        payload=b'1234567890'
        item={'url':release_url('v0.4.120','pkg.zip'),'size':len(payload),
              'digest':'sha256:'+hashlib.sha256(payload).hexdigest()}
        class Reset(io.BytesIO):
            def read1(self,n):
                if self.tell():raise ConnectionResetError()
                return super().read(n)
        for mode in ('range','full','wrong-end','wrong-start','wrong-total','corrupt','mirror','eof'):
            with self.subTest(mode=mode), tempfile.TemporaryDirectory() as directory:
                updater=ApplicationUpdates(directory)
                calls=[]
                def opening(req,**kwargs):
                    calls.append((req.full_url,req.get_header('Range')))
                    if len(calls)==1:
                        return (io.BytesIO if mode=='eof' else Reset)(payload[:3])
                    if mode=='mirror' and len(calls)==2:raise TimeoutError()
                    if mode=='full':return io.BytesIO(payload)
                    body=io.BytesIO(b'damaged' if mode=='corrupt' else payload[3:])
                    body.status=206
                    content_range={'wrong-start':'bytes 2-9/10','wrong-end':'bytes 3-7/10',
                                   'wrong-total':'bytes 3-9/11'}.get(mode,'bytes 3-9/10')
                    body.headers={'Content-Range':content_range}
                    return body
                path=Path(directory)/'package.zip'
                with patch('backend.application_updates.local_https_proxy',return_value=False), \
                     patch.object(updater,'_open_url',side_effect=opening):
                    if mode.startswith('wrong') or mode=='corrupt':
                        with self.assertRaises(ValueError):updater.fetch(item,path)
                        self.assertFalse(path.exists())
                    else:
                        self.assertEqual(updater.fetch(item,path),item['digest'][7:])
                        self.assertEqual(path.read_bytes(),payload)
                self.assertEqual(calls[:2],[(item['url'],None),(item['url'],'bytes=3-')])
                self.assertEqual(len(calls),3 if mode=='mirror' else 2)
                if mode=='mirror':self.assertEqual(calls[-1][1],'bytes=3-')

    def test_last_mirror_redirect_returns_to_original_asset_and_keeps_verified_range(self):
        from backend.application_updates import MIRRORS
        body=b'1234567890'
        digest=hashlib.sha256(body).hexdigest()
        url=release_url('v0.4.120','pkg.zip')
        item={'url':url,'size':len(body),'digest':'sha256:'+digest}
        for outcome in ('resume','corrupt','timeout'):
            with self.subTest(outcome=outcome),tempfile.TemporaryDirectory() as directory:
                updater=ApplicationUpdates(directory)
                path=Path(directory)/'pkg.zip'
                calls=[]
                def opening(req,**kwargs):
                    calls.append((req.full_url,req.get_header('Range'),kwargs['timeout']))
                    if len(calls)==1:return io.BytesIO(body[:3])
                    if len(calls)<2+len(MIRRORS):raise TimeoutError()
                    if len(calls)==2+len(MIRRORS):
                        return ReleaseRedirects().redirect_request(req,None,302,'',{},'https://untrusted.invalid/pkg.zip')
                    if outcome=='timeout':raise TimeoutError()
                    stream=io.BytesIO(body[3:] if outcome=='resume' else b'damaged')
                    stream.status=206
                    stream.headers={'Content-Range':'bytes 3-9/10'}
                    return stream
                with patch('backend.application_updates.local_https_proxy',return_value=False), \
                        patch.object(updater,'_open_url',side_effect=opening):
                    if outcome=='resume':
                        self.assertEqual(updater.fetch(item,path),digest)
                        self.assertEqual(path.read_bytes(),body)
                    else:
                        with self.assertRaisesRegex(ValueError,'SHA256') if outcome=='corrupt' else self.assertRaises(TimeoutError):
                            updater.fetch(item,path)
                        self.assertFalse(path.exists())
                self.assertEqual(len(calls),3+len(MIRRORS))
                self.assertEqual(calls[-1],(url,'bytes=3-',30))

    def test_pinned_package_starts_on_mirror_and_skips_redirect_before_official_resume(self):
        import backend.application_updates as updates
        body=b'0123456789'
        digest=hashlib.sha256(body).hexdigest()
        url=release_url('v0.4.120','pkg.zip')
        item={'url':url,'size':len(body),'digest':'sha256:'+digest}
        for mode in ('ok','resume','damaged'):
            with self.subTest(mode=mode),tempfile.TemporaryDirectory() as directory:
                updater=ApplicationUpdates(directory)
                calls=[]
                def opening(req,**kwargs):
                    calls.append((req.full_url,req.get_header('Range')))
                    if len(calls)==1:
                        return io.BytesIO(body if mode=='ok' else body[:3] if mode=='resume' else b'x'*len(body))
                    if kwargs['extra_hosts']:
                        return ReleaseRedirects(kwargs['extra_hosts']).redirect_request(
                            req,None,301,'',{},'https://unlisted.invalid/pkg.zip')
                    if mode=='damaged':return io.BytesIO(body)
                    stream=io.BytesIO(body[3:])
                    stream.status=206
                    stream.headers={'Content-Range':'bytes 3-9/10'}
                    return stream
                path=Path(directory)/'pkg.zip'
                with patch('backend.application_updates.local_https_proxy',return_value=False), \
                        patch.object(updater,'_open_url',side_effect=opening):
                    self.assertEqual(updater.fetch(item,path,mirror_first=True),digest)
                self.assertEqual(path.read_bytes(),body)
                urls=[updates.mirror_url(m,url) for m in updates.MIRRORS]
                self.assertEqual([c[0] for c in calls],urls[:1] if mode=='ok' else urls+[url])
                self.assertEqual(calls[-1][1],'bytes=3-' if mode=='resume' else None)

    def test_download_cancel_and_existing_file_never_publish_or_overwrite(self):
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory)
            path=Path(directory)/'package.zip'
            item={'url':release_url('v0.4.120','file.zip'),'size':3}
            updater.closing.set()
            with patch.object(updater,'_open_url') as opening:
                with self.assertRaises(RuntimeError):updater.fetch(item,path)
                self.assertFalse(path.exists())
                path.write_bytes(b'previous')
                with self.assertRaises(FileExistsError):updater.fetch(item,path)
                self.assertEqual(path.read_bytes(),b'previous')
                opening.assert_not_called()


    def test_parallel_official_checksum_must_match_before_unpack(self):
        from threading import Event
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            verified=select_release(release(),updater.current)
            verified.update(official_metadata=True)
            verified['asset']['digest']='sha256:'+'b'*64
            updater.change(release=verified)
            started,received=Event(),Event()
            def fetch(item,destination=None,*,mirror_first=False):
                self.assertTrue(mirror_first)
                if not destination:
                    started.set()
                    self.assertTrue(received.wait(2))
                    return ('a'*64+'  '+verified['asset']['name']+'\n').encode()
                self.assertTrue(started.wait(2))
                self.assertEqual(item['digest'],verified['asset']['digest'])
                destination.write_bytes(b'test')
                received.set()
                return 'b'*64
            with patch('backend.application_updates.has_configured_proxy',return_value=False), \
                 patch.object(updater,'fetch',side_effect=fetch), \
                 patch('backend.application_updates.unpack_package') as unpack:
                with self.assertRaisesRegex(ValueError,'摘要与 SHA256'):updater.download()
                unpack.assert_not_called()
            self.assertFalse(list(updater.root.glob('*/package.zip')))
            self.assertNotIn('staged',updater.data)

    def test_mirror_or_old_metadata_cannot_authorize_its_own_checksum(self):
        from backend.application_updates import API_TAG
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            cached=select_release(release(),updater.current)
            cached['asset']['digest']='sha256:'+'1'*64
            updater.change(release=cached)
            with patch('backend.application_updates.local_https_proxy',return_value=False), \
                 patch.object(updater,'_open_url',side_effect=TimeoutError) as opening,patch.object(updater,'fetch') as fetch:
                with self.assertRaises(TimeoutError):updater.download()
                self.assertEqual([(c.args[0].full_url,c.kwargs['extra_hosts']) for c in opening.call_args_list],
                    [(cached['checksum']['url'],()),(API_TAG+cached['tag'],())])
                fetch.assert_not_called()
            self.assertNotIn('staged',updater.data)

    def test_tray_version_uses_checked_release_and_revalidates_cache_after_upgrade(self):
        with tempfile.TemporaryDirectory() as directory:
            updater = ApplicationUpdates(directory, '0.4.119')
            updater.on_checked = Mock()
            stream = io.BytesIO(json.dumps(release()).encode())
            stream.headers = {}
            with patch('backend.application_updates.opener', return_value=SimpleNamespace(open=lambda *a, **kw: stream)):
                updater.check()
            updater.on_checked.assert_called_once_with('0.4.120')
            self.assertEqual(ApplicationUpdates(directory, '0.4.119').snapshot()['available_version'], '0.4.120')
            self.assertEqual(ApplicationUpdates(directory, '0.4.120').snapshot()['available_version'], '')
            updater.data['release']['asset']['url'] = 'invalid'
            self.assertEqual(updater.snapshot()['available_version'], '')

    def test_stable_check_distinguishes_equal_installed_and_newer_installed(self):
        for current, message in (
            ('0.4.120', '当前已是最新版本'),
            ('0.4.121', '当前版本高于最新正式版'),
        ):
            with self.subTest(current=current), tempfile.TemporaryDirectory() as directory:
                updater = ApplicationUpdates(directory, current)
                updater.on_checked = Mock()
                stream = io.BytesIO(json.dumps(release()).encode())
                stream.headers = {}
                with patch('backend.application_updates.opener', return_value=SimpleNamespace(open=Mock(return_value=stream))):
                    updater.check()
                updater.on_checked.assert_called_once_with('')
                state = updater.snapshot()
                self.assertEqual(state['message'], message)
                self.assertEqual(updater.data['message'], message)
                self.assertEqual(state['phase'], 'current')
                self.assertFalse(state['available'])
                self.assertFalse(state['release']['available'])
                self.assertEqual(state['available_version'], '')
                self.assertEqual(state['release']['version'], '0.4.120')
                with patch.object(updater, 'fetch') as fetch, self.assertRaisesRegex(ValueError, '没有更高版本的正式更新'):
                    updater.download()
                fetch.assert_not_called()

    def test_cached_older_release_status_keeps_errors_and_filters_expired_stage(self):
        with tempfile.TemporaryDirectory() as directory:
            previous = ApplicationUpdates(directory, '0.4.119')
            folder = previous.root / uuid.uuid4().hex
            folder.mkdir(parents=True)
            latest = select_release(release(), previous.current)
            staged = {'folder': str(folder), 'sha256': 'a' * 64, 'version': latest['version']}
            for phase in ('current', 'available', 'ready', 'error'):
                with self.subTest(phase=phase):
                    previous.change(release=latest, phase=phase, message='旧缓存状态', staged=staged)
                    updater = ApplicationUpdates(directory, '0.4.121')
                    state = updater.snapshot()
                    self.assertEqual(state['phase'], 'error' if phase == 'error' else 'current')
                    self.assertEqual(
                        state['message'],
                        '旧缓存状态' if phase == 'error' else '当前版本高于最新正式版',
                    )
                    self.assertFalse(state['available'])
                    self.assertFalse(state['release']['available'])
                    self.assertEqual(state['release']['version'], '0.4.120')
                    self.assertNotIn('staged', state)
                    self.assertEqual(updater.data['phase'], phase)
                    self.assertTrue(folder.is_dir())

    def test_short_api_and_manifest_reads_fall_back_without_trusting_the_mirror(self):
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            partial=[io.BytesIO(b'{"id":') for _ in range(2)]
            for response in partial:response.headers={'Content-Length':'500'}
            mirror=io.BytesIO(json.dumps(release()).encode())
            with patch('backend.application_updates.local_https_proxy',return_value=False), \
                 patch.object(updater,'_open_url',side_effect=[*partial,mirror]) as fetch:
                updater.check()
            self.assertEqual(fetch.call_count,3)
            self.assertEqual(updater.snapshot()['phase'],'available')
            self.assertFalse(updater.data['release']['official_metadata'])

    def test_rate_limit_uses_small_release_manifest_with_identical_asset_validation(self):
        from urllib.error import HTTPError
        from backend.application_updates import MANIFEST
        for status in (403,429):
            with self.subTest(status=status),tempfile.TemporaryDirectory() as directory:
                updater=ApplicationUpdates(directory,'0.4.119')
                stream=io.BytesIO(json.dumps(release()).encode());stream.headers={}
                client=SimpleNamespace(open=Mock(side_effect=[HTTPError(API,status,'rate limited',{},None),stream]))
                with patch('backend.application_updates.opener',return_value=client):updater.check()
                self.assertEqual(updater.snapshot()['phase'],'available')
                self.assertEqual(client.open.call_count,2)
                req=client.open.call_args.args[0];self.assertEqual(req.full_url,MANIFEST)
                self.assertIsNone(req.get_header('Authorization'))
                self.assertEqual(updater.data['etag'],'')
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            bad=release();bad['assets'][0]['browser_download_url']='https://evil.com/payload.zip'
            stream=io.BytesIO(json.dumps(bad).encode());stream.headers={}
            client=SimpleNamespace(open=Mock(side_effect=[HTTPError(API,403,'rate limited',{},None),stream]))
            with patch('backend.application_updates.opener',return_value=client),self.assertRaises(RuntimeError):updater.check()
            self.assertNotIn('release',updater.data)
    def test_network_errors_explain_ssl_timeout_and_dns_without_disabling_tls(self):
        import socket,ssl
        from urllib.error import URLError
        from backend.application_updates import update_error
        for reason,expected in ((ssl.SSLCertVerificationError('certificate verify failed'),'证书'),
                                (ssl.SSLError('UNEXPECTED_EOF_WHILE_READING'),'SSL'),
                                (TimeoutError(),'超时'),(socket.gaierror('dns'),'DNS'),
                                (ConnectionRefusedError('secret-proxy-user:password'),'系统代理')):
            with self.subTest(reason=type(reason).__name__):
                message=update_error(URLError(reason));self.assertIn(expected,message)
                self.assertNotIn('password',message)
        self.assertEqual(update_error(ValueError('bad checksum')),'bad checksum')
    def test_only_higher_stable_release_and_exact_repo_assets(self):
        self.assertTrue(select_release(release(),'0.4.119')['available'])
        for current in ('0.4.120','0.4.121','0.5.0'):
            self.assertFalse(select_release(release(),current)['available'])
        for field,value in (('draft',True),('prerelease',True),('tag_name','v0.4.120-rc'),('id',True)):
            item=release();item[field]=value
            with self.subTest(field=field),self.assertRaises(ValueError):select_release(item,'0.4.119')
        for field,value in (('browser_download_url','https://github.com/evil/repo/payload.exe'),('size',2**40),('digest','md5:abc'),('state','new'),('id',False)):
            item=release();item['assets'][0][field]=value
            with self.subTest(field=field),self.assertRaises(ValueError):select_release(item,'0.4.119')
        item=release();item['assets'].append(item['assets'][0])
        with self.assertRaises(ValueError):select_release(item,'0.4.119')

    def test_checksum_binds_filename_and_redirects_require_trusted_https(self):
        text=b'a'*64+b'  package.zip\n'
        self.assertEqual(parse_checksum(text,'package.zip'),'a'*64)
        with self.assertRaises(ValueError):parse_checksum(text,'other.zip')
        handler=ReleaseRedirects();request=Request(API)
        for url in ('http://github.com/test','https://evil.com/test','https://github.com:444/test','https://user@github.com/test'):
            with self.subTest(url=url),self.assertRaises(ValueError):handler.redirect_request(request,None,302,'',{},url)
        self.assertEqual(handler.redirect_request(request,None,302,'',{},'https://release-assets.githubusercontent.com/test').full_url,
                         'https://release-assets.githubusercontent.com/test')

    def package(self, folder, additional=None, checksum=None):
        exe=b'MZ example exe';path=folder/'package.zip'
        with zipfile.ZipFile(path,'w') as bundle:
            bundle.writestr('151500px-menu.exe',exe)
            bundle.writestr('151500px-menu.exe.sha256',(checksum or hashlib.sha256(exe).hexdigest())+'  151500px-menu.exe\n')
            bundle.writestr('151500px-menu-UXP-0.4.120.zip',b'plugin')
            if additional:
                entry=zipfile.ZipInfo('placeholder');entry.filename=additional
                bundle.writestr(entry,b'bad')
        return path

    def test_zip_never_extracts_untrusted_paths_and_rejects_bad_hash_version(self):
        for unsafe in ('../other.exe','/other.exe','C:/other.exe','folder\\other.exe'):
            with tempfile.TemporaryDirectory() as directory:
                folder=Path(directory);package=self.package(folder,unsafe)
                with self.subTest(path=unsafe),self.assertRaises(ValueError):unpack_package(package,folder,'0.4.120',sha256(package))
                self.assertFalse((folder/'151500px-menu.exe').exists())
        with tempfile.TemporaryDirectory() as directory:
            folder=Path(directory);package=self.package(folder)
            with self.assertRaises(ValueError):unpack_package(package,folder,'0.4.120','0'*64)
            with patch('backend.application_updates.executable_version',return_value='0.4.119'),self.assertRaises(ValueError):
                unpack_package(package,folder,'0.4.120',sha256(package))
        with tempfile.TemporaryDirectory() as directory:
            folder=Path(directory);package=self.package(folder,checksum='0'*64)
            with self.assertRaises(ValueError):unpack_package(package,folder,'0.4.120',sha256(package))
        with tempfile.TemporaryDirectory() as directory:
            folder=Path(directory);package=self.package(folder)
            with patch('backend.application_updates.executable_version',return_value='0.4.120'):
                result=unpack_package(package,folder,'0.4.120',sha256(package))
                self.assertEqual(result['sha256'],sha256(folder/'151500px-menu.exe'))

    def test_apply_identity_downgrade_tamper_and_other_service_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            runtime=Path(directory);folder=runtime/'application-updates'/uuid.uuid4().hex;folder.mkdir(parents=True)
            target=runtime/'app/151500px-menu.exe';target.parent.mkdir();target.write_bytes(b'old')
            helper=folder/'update-host.exe';helper.write_bytes(b'new')
            source=folder/'151500px-menu.exe';source.write_bytes(b'new')
            job={'schema':1,'id':folder.name,'runtime':str(runtime),'target':str(target),'old_version':'0.4.119',
                 'new_version':'0.4.120','old_sha256':sha256(target),'new_sha256':sha256(source),
                 'pids':[123],'port':15151,'headless':True,'no_desktop':True}
            path=folder/'job.json';atomic_json(path,job)
            def metadata(path):return '0.4.120' if Path(path)==source else '0.4.119'
            with patch('backend.update_helper.executable_version',side_effect=metadata):
                self.assertEqual(validate_job(path,helper)[2],target)
                legacy=target.with_name('PhotoshopMenu.exe');legacy.write_bytes(b'old')
                job['target']=str(legacy);atomic_json(path,job)
                self.assertEqual(validate_job(path,helper)[2],legacy)
                job['target']=str(target);atomic_json(path,job)
                source.write_bytes(b'changed')
                with self.assertRaises(ValueError):validate_job(path,helper)
                source.write_bytes(b'new');job['new_version']='0.4.119';atomic_json(path,job)
                with self.assertRaises(ValueError):validate_job(path,helper)
            health={'app':'photoshop-menu','version':'0.4.120','executable':str(target),'pid':123,'ready':True}
            self.assertTrue(health_matches(health,target,'0.4.120'))
            for ready in (False, None, 1, 'true'):
                health['ready']=ready
                self.assertFalse(health_matches(health,target,'0.4.120'))
            del health['ready']
            self.assertFalse(health_matches(health,target,'0.4.120'))
            health['ready']=True
            health['executable']=str(runtime/'other.exe');self.assertFalse(health_matches(health,target,'0.4.120'))

    def test_replace_preserves_unrelated_files_and_receipt_ownership(self):
        with tempfile.TemporaryDirectory() as directory:
            runtime=Path(directory);old=runtime/'151500px-menu.exe';new=runtime/'candidate.exe'
            old.write_bytes(b'old');new.write_bytes(b'new');settings=runtime/'settings.json';settings.write_text('user settings')
            receipt=runtime/'offline-install.json';atomic_json(receipt,{'owned':{str(old):sha256(old)},'version':'0.4.119'})
            original=sha256(old);replace(new,old)
            update_receipt(runtime,old,original,sha256(new),'0.4.120')
            self.assertEqual(old.read_bytes(),b'new');self.assertEqual(settings.read_text(),'user settings')
            self.assertEqual(json.loads(receipt.read_text())['owned'][str(old)],sha256(new))
            saved=receipt.read_bytes();update_receipt(runtime,old,'0'*64,'1'*64,'0.4.121');self.assertEqual(receipt.read_bytes(),saved)

    def test_update_wait_timeout_never_kills_or_replaces(self):
        kernel=SimpleNamespace(WaitForSingleObject=Mock(return_value=258))
        with self.assertRaises(TimeoutError):wait_processes(kernel,[1],seconds=0)
        self.assertFalse(kernel.WaitForSingleObject.called)

    def test_failed_new_start_restores_actual_old_bytes_receipt_and_config(self):
        from backend.update_helper import apply
        with tempfile.TemporaryDirectory() as directory:
            runtime=Path(directory);folder=runtime/'application-updates'/uuid.uuid4().hex;folder.mkdir(parents=True)
            target=runtime/'151500px-menu.exe';target.write_bytes(b'old exe')
            source=folder/'151500px-menu.exe';source.write_bytes(b'new exe')
            (runtime/'settings.json').write_bytes(b'keep user settings')
            atomic_json(runtime/'offline-install.json',{'owned':{str(target):sha256(target)},'version':'0.4.119'})
            saved=(runtime/'offline-install.json').read_bytes()
            job={'id':folder.name,'runtime':str(runtime),'old_sha256':sha256(target),'new_sha256':sha256(source),
                 'old_version':'0.4.119','new_version':'0.4.120','pids':[123],'port':15163,'headless':True,'no_desktop':True}
            process=SimpleNamespace(poll=lambda:1)
            with patch('backend.update_helper.validate_job',return_value=(job,folder,target,source)),\
                 patch('backend.update_helper.open_processes',return_value=(SimpleNamespace(),[])),\
                 patch('backend.update_helper.wait_processes'),\
                 patch('backend.update_helper.executable_version',return_value='0.4.120'),\
                 patch('backend.update_helper.launch',return_value=process) as launch_mock,\
                 patch('backend.update_helper.build_opener',return_value=SimpleNamespace(open=Mock(side_effect=OSError('startup failed')))):
                apply(folder/'job.json')
            self.assertEqual(target.read_bytes(),b'old exe')
            self.assertEqual((runtime/'offline-install.json').read_bytes(),saved)
            self.assertEqual((runtime/'settings.json').read_bytes(),b'keep user settings')
            self.assertEqual(json.loads((folder/'result.json').read_text('utf-8'))['phase'],'rolled-back')
            self.assertEqual(launch_mock.call_count,2)

    def test_onedir_package_unpack_validate_replace_and_rollback(self):
        from backend.update_helper import apply
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            exe = b'MZ onedir exe'
            pkg = folder / 'onedir.zip'
            with zipfile.ZipFile(pkg, 'w') as bundle:
                bundle.writestr('151500px-menu/151500px-menu.exe', exe)
                bundle.writestr('151500px-menu/_internal/python311.dll', b'dll-new')
                bundle.writestr('151500px-menu/_internal/native/MenuHost.exe', b'menu-new')
                bundle.writestr('151500px-menu.exe.sha256', hashlib.sha256(exe).hexdigest() + '  151500px-menu.exe\n')
                bundle.writestr('151500px-menu-UXP-0.4.120.zip', b'plugin')
            stage = folder / 'stage'
            stage.mkdir()
            with patch('backend.application_updates.executable_version', return_value='0.4.120'):
                staged = unpack_package(pkg, stage, '0.4.120', sha256(pkg))
            self.assertEqual(staged['layout'], 'onedir')
            self.assertEqual(staged['internal_sha256'], directory_sha256(stage / '_internal'))
            self.assertEqual((stage / '_internal/native/MenuHost.exe').read_bytes(), b'menu-new')

            # Reject tampered _internal in validate_job and verify rollback restores old _internal + exe
            runtime = folder / 'runtime'
            job_dir = runtime / 'application-updates' / uuid.uuid4().hex
            job_dir.mkdir(parents=True)
            app_dir = runtime / 'app'
            app_dir.mkdir()
            target = app_dir / '151500px-menu.exe'
            target.write_bytes(b'old exe')
            (app_dir / '_internal/native').mkdir(parents=True)
            (app_dir / '_internal/native/MenuHost.exe').write_bytes(b'menu-old')
            source = job_dir / '151500px-menu.exe'
            source.write_bytes(exe)
            helper = job_dir / 'update-host.exe'
            helper.write_bytes(exe)
            (job_dir / '_internal/native').mkdir(parents=True)
            (job_dir / '_internal/python311.dll').write_bytes(b'dll-new')
            (job_dir / '_internal/native/MenuHost.exe').write_bytes(b'menu-new')
            job = {
                'schema': 1, 'id': job_dir.name, 'runtime': str(runtime), 'target': str(target),
                'old_version': '0.4.119', 'new_version': '0.4.120',
                'old_sha256': sha256(target), 'new_sha256': sha256(source),
                'layout': 'onedir', 'internal_sha256': directory_sha256(job_dir / '_internal'),
                'pids': [123], 'port': 15163, 'headless': True, 'no_desktop': True,
            }
            atomic_json(job_dir / 'job.json', job)
            def metadata(p): return '0.4.120' if Path(p) == source else '0.4.119'
            with patch('backend.update_helper.executable_version', side_effect=metadata):
                self.assertEqual(validate_job(job_dir / 'job.json', helper)[2], target)
                (job_dir / '_internal/python311.dll').write_bytes(b'tampered')
                with self.assertRaises(ValueError):
                    validate_job(job_dir / 'job.json', helper)
                (job_dir / '_internal/python311.dll').write_bytes(b'dll-new')

            process = SimpleNamespace(poll=lambda: 1)
            with patch('backend.update_helper.validate_job', return_value=(job, job_dir, target, source)),\
                 patch('backend.update_helper.open_processes', return_value=(SimpleNamespace(), [])),\
                 patch('backend.update_helper.wait_processes'),\
                 patch('backend.update_helper.executable_version', return_value='0.4.120'),\
                 patch('backend.update_helper.launch', return_value=process) as launch_mock,\
                 patch('backend.update_helper.build_opener', return_value=SimpleNamespace(open=Mock(side_effect=OSError('fail')))):
                apply(job_dir / 'job.json')
            self.assertEqual(target.read_bytes(), b'old exe')
            self.assertEqual((app_dir / '_internal/native/MenuHost.exe').read_bytes(), b'menu-old')
            self.assertFalse((app_dir / '_internal/python311.dll').exists())
            self.assertEqual(json.loads((job_dir / 'result.json').read_text('utf-8'))['phase'], 'rolled-back')
            self.assertEqual(launch_mock.call_count, 2)

    def test_mixed_launcher_requires_live_service_and_unchanged_entry(self):
        with tempfile.TemporaryDirectory() as directory:
            runtime = Path(directory).resolve()
            folder = runtime / 'application-updates' / uuid.uuid4().hex
            (folder / '_internal').mkdir(parents=True)
            (folder / '_internal/PYZ.pyz').write_bytes(b'new runtime')
            internal = runtime / 'app/_internal'
            internal.mkdir(parents=True)
            pyz = internal / 'PYZ.pyz'
            pyz.write_bytes(b'old runtime')
            target = internal.parent / '151500px-menu.exe'
            target.write_bytes(b'old launcher')
            source, helper = folder / target.name, folder / 'update-host.exe'
            source.write_bytes(b'new launcher')
            helper.write_bytes(source.read_bytes())
            job = dict(schema=1, id=folder.name, runtime=str(runtime), target=str(target),
                       old_version='0.4.873', new_version='0.4.875', old_sha256=sha256(target),
                       new_sha256=sha256(source), layout='onedir', internal_sha256=directory_sha256(folder / '_internal'),
                       pids=[123], port=15163, headless=True, no_desktop=True)
            path = folder / 'job.json'
            atomic_json(path, job)
            health = dict(app='photoshop-menu', ready=True, pid=123, version='0.4.873',
                          executable=str(target), resource_root=str(internal))
            launcher = '0.4.872'
            with patch('backend.update_helper.executable_version', side_effect=lambda p: launcher if p == target else '0.4.875'), \
                 patch('backend.update_helper._running_service', return_value=health) as query:
                self.assertEqual(validate_job(path, helper)[2], target)
                query.assert_called_once_with(15163)
                for key, value in [('pid', 999), ('ready', False), ('version', launcher),
                                   ('executable', str(helper)), ('resource_root', str(folder / '_internal'))]:
                    with self.subTest(key=key), self.assertRaisesRegex(ValueError, '无法确认原服务'):
                        query.return_value = {**health, key: value}
                        validate_job(path, helper)
                query.side_effect = TimeoutError()
                with self.assertRaisesRegex(ValueError, '无法确认原服务'):
                    validate_job(path, helper)
                query.reset_mock()
                for launcher in ('0.4.876', '0.4.875'):
                    with self.assertRaisesRegex(ValueError, '无法安全更新'):
                        validate_job(path, helper)
                launcher = '0.4.872'
                atomic_json(path, {**job, 'layout': 'onefile'})
                with self.assertRaisesRegex(ValueError, '无法安全更新'):
                    validate_job(path, helper)
                atomic_json(path, job)
                pyz.unlink()
                with self.assertRaisesRegex(ValueError, '运行目录'):
                    validate_job(path, helper)
                target.write_bytes(b'changed')
                with self.assertRaisesRegex(ValueError, '摘要已改变'):
                    validate_job(path, helper)
                query.assert_not_called()

    def test_runtime_changed_while_waiting_is_not_replaced_or_relaunched(self):
        from backend.update_helper import apply
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory).resolve()
            target = folder / 'app/151500px-menu.exe'
            pyz = target.parent / '_internal/PYZ.pyz'
            pyz.parent.mkdir(parents=True)
            pyz.write_bytes(b'old')
            target.write_bytes(b'launcher')
            job = dict(layout='onedir', id='test', pids=[123], old_sha256=sha256(target))
            with patch('backend.update_helper.validate_job', return_value=(job, folder, target, folder / target.name)), \
                 patch('backend.update_helper.open_processes', return_value=(SimpleNamespace(), [])), \
                 patch('backend.update_helper.wait_processes', side_effect=lambda *_: pyz.write_bytes(b'unexpected')), \
                 patch('backend.update_helper.wait_for_app_processes', return_value=[]), \
                 patch('backend.update_helper.launch') as launch:
                apply(folder / 'job.json')
            result = json.loads((folder / 'result.json').read_text('utf8'))
            self.assertEqual(result['phase'], 'error')
            self.assertIn('等待期间已改变', result['message'])
            self.assertEqual(pyz.read_bytes(), b'unexpected')
            self.assertEqual(target.read_bytes(), b'launcher')
            launch.assert_not_called()

    def test_recheck_offers_repair_release_instead_of_stale_installer(self):
        with tempfile.TemporaryDirectory() as directory:
            updater = ApplicationUpdates(directory, '0.4.873')
            folder = updater.root / uuid.uuid4().hex
            folder.mkdir(parents=True)
            stage = dict(folder=str(folder), version='0.4.874', sha256='a'*64)
            updater.change(phase='ready', staged=stage)
            updater._record_release(select_release(release('0.4.874'), updater.current), 'a')
            self.assertEqual(updater.snapshot()['staged'], stage)
            updater._record_release(select_release(release('0.4.875'), updater.current), 'b')
            state = ApplicationUpdates(directory, updater.current).snapshot()
            self.assertNotIn('staged', state)
            self.assertEqual(state['available_version'], '0.4.875')
            self.assertTrue(folder.is_dir())

    def test_interrupted_download_does_not_clear_previously_verified_stage(self):
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            folder=updater.root/uuid.uuid4().hex;folder.mkdir(parents=True)
            updater.change(phase='downloading',staged={'folder':str(folder),'sha256':'a'*64,'version':'0.4.120'})
            restarted=ApplicationUpdates(directory,'0.4.119')
            self.assertEqual(restarted.snapshot()['phase'],'error')
            self.assertEqual(restarted.snapshot()['staged']['version'],'0.4.120')
            self.assertNotIn('staged',ApplicationUpdates(directory,'0.4.120').snapshot())


class UpdateAsyncTests(unittest.IsolatedAsyncioTestCase):
    async def test_resident_check_discovers_new_release_without_restart(self):
        from urllib.error import HTTPError
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.120')
            updater.on_checked=Mock()
            clock=SimpleNamespace(now=1000)
            clock.time=lambda:clock.now
            requests=[]
            def fetch(url,headers):
                requests.append((clock.now,headers.get('If-None-Match')))
                clock.now+=2
                if len(requests)==3:
                    raise HTTPError(url,304,'Not modified',{},None)
                v='0.4.120' if len(requests)==1 else '0.4.121'
                return select_release(release(v),updater.current),v
            async def sleep(seconds):
                self.assertGreater(seconds,0)
                self.assertLessEqual(seconds,60)
                if updater.worker:
                    await updater.worker
                if len(requests)==3:
                    updater.closing.set()
                clock.now+=seconds
                self.assertLess(clock.now,1800)
            with patch('backend.application_updates.time',clock), \
                 patch('backend.application_updates.asyncio.sleep',sleep), \
                 patch.object(updater,'_fetch_official_api_release',side_effect=fetch), \
                 patch.object(updater,'download') as download:
                await updater.periodic()
                download.assert_not_called()
            self.assertEqual(requests,[(1000,None),(1302,'0.4.120'),(1604,'0.4.121')])
            self.assertEqual([c.args[0] for c in updater.on_checked.call_args_list],['','0.4.121','0.4.121'])
            self.assertEqual(updater.snapshot()['available_version'],'0.4.121')

    async def test_periodic_check_survives_temporary_state_error(self):
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            sleeps=[]
            async def sleep(seconds):
                sleeps.append(seconds)
                if len(sleeps)==2:
                    updater.closing.set()
            with patch('backend.application_updates.asyncio.sleep',sleep), \
                 patch.object(updater,'start',side_effect=[OSError('state file busy'),{}]) as start, \
                 self.assertLogs(level='ERROR'):
                await updater.periodic()
            self.assertEqual(sleeps,[60,60])
            self.assertEqual(start.call_count,2)
            start.assert_called_with('check',automatic=True)

    async def test_shutdown_abandons_only_read_only_metadata_and_discards_late_result(self):
        for fail in (False,True):
            with self.subTest(fail=fail),tempfile.TemporaryDirectory() as directory:
                updater=ApplicationUpdates(directory,'0.4.119')
                updater.change(phase='idle',message='previous',last_attempt=0)
                updater.on_checked=Mock()
                entered=threading.Event()
                release_read=threading.Event()
                threads=[]
                def stalled(*args):
                    threads.append(threading.current_thread())
                    entered.set()
                    if not release_read.wait(5) or fail:
                        raise TimeoutError('slow read')
                    return select_release(release(),updater.current),'etag'
                with patch.object(updater,'_fetch_official_api_release',side_effect=stalled), \
                     patch.object(updater,'_fetch_manifest_release') as fallback:
                    try:
                        updater.schedule=asyncio.create_task(updater.periodic())
                        self.assertTrue(await asyncio.to_thread(entered.wait,2))
                        self.assertEqual(updater.snapshot()['phase'],'checking')
                        self.assertTrue(threads[0].daemon)
                        updater.change(auto_check=False)
                        await asyncio.wait_for(updater.close(),1)
                        self.assertTrue(updater.worker.done())
                        self.assertTrue(threads[0].is_alive())
                        saved=updater.path.read_bytes()
                        state=ApplicationUpdates(directory,updater.current).snapshot()
                        self.assertFalse(state['auto_check'])
                        self.assertEqual((state['phase'],state['message']),('idle','previous'))
                        self.assertNotIn('last_checked',state)
                        with self.assertRaises(RuntimeError):
                            updater.start('check')
                    finally:
                        release_read.set()
                        for thread in threads:
                            await asyncio.to_thread(thread.join,2)
                    await asyncio.sleep(0)
                    self.assertEqual(saved,updater.path.read_bytes())
                    updater.on_checked.assert_not_called()
                    fallback.assert_not_called()

    async def test_auto_check_can_close_before_worker_starts_or_after_completion(self):
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            with patch.object(updater,'_read_release') as read:
                updater.start('check',automatic=True)
                await updater.close()
                read.assert_not_called()
            self.assertEqual(updater.snapshot()['phase'],'idle')
            updater=ApplicationUpdates(directory,updater.current)
            updater.on_checked=Mock()
            result=select_release(release(),updater.current)
            with patch.object(updater,'_fetch_official_api_release',return_value=(result,'fresh')):
                updater.start('check',automatic=True)
                await updater.worker
            updater.on_checked.assert_called_once_with('0.4.120')
            await updater.close()
            self.assertEqual(updater.snapshot()['phase'],'available')
            self.assertEqual(updater.data['etag'],'fresh')

    async def test_shutdown_still_waits_for_manual_download(self):
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            started=threading.Event()
            finished=threading.Event()
            def download():
                started.set()
                finished.wait(5)
            with patch.object(updater,'download',side_effect=download):
                with self.assertRaises(ValueError):
                    updater.start('download',automatic=True)
                updater.start('download')
                try:
                    self.assertTrue(await asyncio.to_thread(started.wait,2))
                    close=asyncio.create_task(updater.close())
                    await asyncio.sleep(0)
                    self.assertTrue(updater.closing.is_set())
                    self.assertFalse(close.done())
                finally:
                    finished.set()
                await asyncio.wait_for(close,2)

    async def test_invalid_stage_allows_redownload_and_keeps_files_for_diagnosis(self):
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            folder=updater.root/uuid.uuid4().hex
            (folder/'_internal').mkdir(parents=True)
            stage=dict(folder=str(folder),version='0.4.120',layout='onedir',sha256='a'*64,internal_sha256='b'*64)
            updater.change(phase='ready',staged=stage,release=select_release(release(),updater.current))
            self.assertNotIn('staged',updater.snapshot())
            self.assertEqual(updater.snapshot()['phase'],'error')
            exe=folder/'151500px-menu.exe'
            exe.write_bytes(b'changed')
            self.assertTrue(updater.snapshot()['staged'])
            self.assertFalse(updater.check_due(100000))
            with patch('backend.application_updates.subprocess.Popen') as run:
                with self.assertRaisesRegex(ValueError,'暂存应用'):
                    await updater._prepare_install(15151,True,False)
                run.assert_not_called()
            self.assertTrue(exe.exists())
            state=ApplicationUpdates(directory,updater.current).snapshot()
            self.assertEqual(state['phase'],'error')
            self.assertFalse(state.get('staged'))
            self.assertEqual(state['available_version'],'0.4.120')

    async def test_network_truncation_or_digest_mismatch_never_prepares_install(self):
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            item={'url':release_url('v0.4.120','package.zip'),'size':5,'digest':None}
            for payload,digest in ((b'ab',None),(b'abcdef',None),(b'abcde','sha256:'+'0'*64)):
                with self.subTest(payload=payload,digest=digest):
                    item['digest']=digest
                    stream=io.BytesIO(payload)
                    with patch('backend.application_updates.opener',return_value=SimpleNamespace(open=lambda *a,**k:stream)):
                        with self.assertRaises(ValueError):updater.fetch(item)
            self.assertNotIn('staged',updater.snapshot())

    async def test_conditionally_cached_release_is_revalidated_against_running_version(self):
        from urllib.error import HTTPError
        for current, message in (
            ('0.4.120', '当前已是最新版本'),
            ('0.4.121', '当前版本高于最新正式版'),
        ):
            with self.subTest(current=current), tempfile.TemporaryDirectory() as directory:
                updater = ApplicationUpdates(directory, current)
                updater.change(release=select_release(release(), '0.4.119'), etag='cached')
                client = SimpleNamespace(open=Mock(side_effect=HTTPError(API, 304, 'Not modified', {}, None)))
                with patch('backend.application_updates.opener', return_value=client):
                    updater.check()
                state = updater.snapshot()
                self.assertEqual(state['phase'], 'current')
                self.assertEqual(state['message'], message)
                self.assertEqual(state['release']['version'], '0.4.120')
                self.assertFalse(state['available'])
                self.assertEqual(client.open.call_args.args[0].get_header('If-none-match'), 'cached')

    async def test_download_job_returns_immediately_and_preserves_error_without_install(self):
        with tempfile.TemporaryDirectory() as directory:
            updater=ApplicationUpdates(directory,'0.4.119')
            with patch.object(updater,'download',side_effect=ValueError('bad checksum')):
                updater.start('download');self.assertEqual(updater.snapshot()['phase'],'downloading')
                with self.assertRaises(RuntimeError):updater.start('check')
                await updater.worker
            self.assertEqual(updater.snapshot()['phase'],'error');self.assertIn('bad checksum',updater.snapshot()['error'])
            self.assertNotIn('job',updater.snapshot());await updater.close()

    async def test_install_is_refused_for_busy_pending_menu_or_startup_without_invoking_helper(self):
        from backend.main import Application
        with tempfile.TemporaryDirectory() as directory:
            bridge=SimpleNamespace(busy=False,replace_scripts=Mock(),transport=SimpleNamespace(pending=SimpleNamespace(value=None,error=None)))
            app=Application(15163,bridge=bridge,runtime=directory)
            app.application_updates.prepare_install=AsyncMock()
            for setting,value in (('busy',True),('pending','unconfirmed'),('menu',True),('lock',True)):
                bridge.busy=setting=='busy';bridge.transport.pending.value=value if setting=='pending' else None
                app.desktop=SimpleNamespace(visible=setting=='menu')
                if setting=='lock':await app.operation_lock.acquire()
                with self.subTest(setting=setting),self.assertRaises(RuntimeError):await app.dispatch('application.update.install',{})
                if setting=='lock':app.operation_lock.release()
            app.application_updates.prepare_install.assert_not_called()
            self.assertFalse(app.updating);self.assertFalse(app.stop_event.is_set())

    async def test_check_and_fetch_fallback_to_mirrors_with_strict_sha256_and_redirect_guards(self):
        from urllib.error import URLError
        from backend.application_updates import MIRRORS, mirror_host
        handler = ReleaseRedirects(extra_hosts=(mirror_host(MIRRORS[0]),))
        req = Request(API)
        self.assertEqual(
            handler.redirect_request(req, None, 302, '', {}, f'https://{mirror_host(MIRRORS[0])}/test').full_url,
            f'https://{mirror_host(MIRRORS[0])}/test',
        )
        with self.assertRaises(ValueError):
            handler.redirect_request(req, None, 302, '', {}, 'https://evil-mirror.example/test')

        with tempfile.TemporaryDirectory() as directory:
            updater = ApplicationUpdates(directory, '0.4.119')
            good_manifest = io.BytesIO(json.dumps(release()).encode())
            good_manifest.headers = {}
            called_urls = []

            def fake_open(request, timeout=0):
                called_urls.append(request.full_url)
                if len(called_urls) <= 2:
                    raise URLError('blocked direct')
                return good_manifest

            with patch('backend.application_updates.local_https_proxy',return_value=False), \
                 patch('backend.application_updates.opener', return_value=SimpleNamespace(open=fake_open)):
                updater.check()
            self.assertEqual(updater.snapshot()['phase'], 'available')
            self.assertTrue(called_urls[-1].startswith(MIRRORS[0]))

            # Asset fetch falls back when direct fails and skips a corrupted mirror
            payload = b'verified-zip-bytes'
            expected_digest = 'sha256:' + hashlib.sha256(payload).hexdigest()
            item = {'url': release_url('v0.4.120', 'package.zip'), 'size': len(payload), 'digest': expected_digest}
            fetch_urls = []

            def fake_fetch_open(request, timeout=0):
                fetch_urls.append(request.full_url)
                if len(fetch_urls) == 1:
                    raise TimeoutError('direct stalled')
                if len(fetch_urls) == 2:
                    return io.BytesIO(b'tampered-zip-bytes')
                return io.BytesIO(payload)

            dest = Path(directory) / 'pkg.zip'
            with patch('backend.application_updates.local_https_proxy',return_value=False), \
                 patch('backend.application_updates.opener', return_value=SimpleNamespace(open=fake_fetch_open)):
                got_sha = updater.fetch(item, dest)
            self.assertEqual(got_sha, hashlib.sha256(payload).hexdigest())
            self.assertEqual(dest.read_bytes(), payload)
            self.assertTrue(fetch_urls[1].startswith(MIRRORS[0]))
            self.assertTrue(fetch_urls[2].startswith(MIRRORS[1]))

    def test_winhttp_proxy_parser_and_live_pac_call_safe(self):
        from backend.application_updates import _parse_winhttp_proxy, _resolve_windows_pac_proxy
        self.assertEqual(
            _parse_winhttp_proxy('127.0.0.1:7890'),
            {'http': 'http://127.0.0.1:7890', 'https': 'http://127.0.0.1:7890'},
        )
        self.assertEqual(
            _parse_winhttp_proxy('http=127.0.0.1:8080;https=127.0.0.1:8443'),
            {'http': 'http://127.0.0.1:8080', 'https': 'http://127.0.0.1:8443'},
        )
        self.assertEqual(
            _parse_winhttp_proxy('PROXY 127.0.0.1:7890; DIRECT'),
            {'http': 'http://127.0.0.1:7890', 'https': 'http://127.0.0.1:7890'},
        )
        self.assertIsNone(_parse_winhttp_proxy('DIRECT'))
        # Live WinHTTP call must not crash or fail with ctypes pointer truncation on x64 Windows.
        res = _resolve_windows_pac_proxy(API)
        self.assertTrue(res is None or isinstance(res, dict))

    def test_configured_proxy_prefers_official_and_direct_prefers_mirrors(self):
        import backend.application_updates as updates
        for proxied in (True, False):
            with self.subTest(proxied=proxied), tempfile.TemporaryDirectory() as directory:
                updater = ApplicationUpdates(directory, '0.4.119')
                verified = select_release(release(), updater.current)
                verified.update(official_metadata=True)
                digest = hashlib.sha256(b'zip').hexdigest()
                verified['asset']['digest'] = 'sha256:' + digest
                updater.change(release=verified)
                seen_mirror_first = []
                def fake_fetch(item, destination=None, *, mirror_first=False):
                    seen_mirror_first.append(mirror_first)
                    if destination is None:
                        return (digest + '  ' + verified['asset']['name'] + '\n').encode()
                    destination.write_bytes(b'zip')
                    return digest
                with patch('backend.application_updates.has_configured_proxy', return_value=proxied), \
                     patch.object(updater, 'fetch', side_effect=fake_fetch), \
                     patch.object(updates, 'unpack_package', return_value={'version': '0.4.120', 'sha256': digest, 'folder': directory}):
                    updater.download()
                self.assertEqual(seen_mirror_first, [not proxied, not proxied])

    def test_slow_mirrors_fallback_to_fastest_mirror_when_direct_official_fails(self):
        import backend.application_updates as updates
        body = b'0123456789' * 4
        digest = hashlib.sha256(body).hexdigest()
        url = release_url('v0.4.120', 'pkg.zip')
        item = {'url': url, 'size': len(body), 'digest': 'sha256:' + digest}
        with tempfile.TemporaryDirectory() as directory:
            updater = ApplicationUpdates(directory)
            path = Path(directory) / 'pkg.zip'
            calls = []
            def fake_transfer(req_url, req_item, file, hosts, label, allow_stall_switch):
                calls.append((req_url, allow_stall_switch, file.tell()))
                if len(calls) == 1:
                    file.write(body[:10])
                    updater.speed_bps = 120 * 1024
                    raise TimeoutError('slow mirror 1')
                if len(calls) == 2:
                    file.write(body[10:15])
                    updater.speed_bps = 60 * 1024
                    raise TimeoutError('slow mirror 2')
                if len(calls) == 3:
                    raise TimeoutError('official direct timed out')
                self.assertFalse(allow_stall_switch)
                file.write(body[file.tell():])
                return digest
            with patch.object(updater, '_transfer', side_effect=fake_transfer):
                self.assertEqual(updater.fetch(item, path, mirror_first=True), digest)
            self.assertEqual(path.read_bytes(), body)
            self.assertEqual(len(calls), 4)
            # Final fallback resumes on the faster mirror (MIRRORS[0]) without stall switch.
            self.assertTrue(calls[-1][0].startswith(updates.MIRRORS[0]))
            self.assertFalse(calls[-1][1])
            self.assertEqual(calls[-1][2], 15)

    def test_mirror_subdomain_redirect_allowed_and_foreign_rejected(self):
        handler = ReleaseRedirects(extra_hosts=('gh-proxy.org',))
        req = Request(API)
        self.assertEqual(
            handler.redirect_request(req, None, 302, '', {}, 'https://edge.gh-proxy.org/pkg.zip').full_url,
            'https://edge.gh-proxy.org/pkg.zip',
        )
        for bad in ('https://evil-gh-proxy.org/pkg.zip', 'https://evil.example/pkg.zip', 'http://edge.gh-proxy.org/pkg.zip'):
            with self.subTest(bad=bad), self.assertRaises(ValueError):
                handler.redirect_request(req, None, 302, '', {}, bad)

    def test_check_retries_api_direct_when_local_proxy_fails(self):
        with tempfile.TemporaryDirectory() as directory:
            updater = ApplicationUpdates(directory, '0.4.119')
            stream = io.BytesIO(json.dumps(release()).encode())
            stream.headers = {'ETag': '"v1"'}
            calls = []
            def fake_open(req, *, timeout, extra_hosts=(), direct=False):
                calls.append((req.full_url, extra_hosts, direct))
                if not direct:
                    raise TimeoutError('local proxy stalled')
                return stream
            with patch('backend.application_updates.local_https_proxy', return_value=True), \
                 patch.object(updater, '_open_url', side_effect=fake_open):
                updater.check()
            self.assertEqual(calls, [(API, (), False), (API, (), True)])
            self.assertTrue(updater.data['release']['official_metadata'])

    def test_mirror_manifest_verified_via_official_api_tag_when_github_com_blocked(self):
        import backend.application_updates as updates
        payload = b'official-release-zip'
        pkg_sha = hashlib.sha256(payload).hexdigest()
        sha_body = (pkg_sha + '  151500px-menu-Backend-0.4.120.zip\n').encode()
        sha_digest = 'sha256:' + hashlib.sha256(sha_body).hexdigest()
        official_doc = release('0.4.120')
        official_doc['assets'][0]['size'] = len(payload)
        official_doc['assets'][0]['digest'] = 'sha256:' + pkg_sha
        official_doc['assets'][1]['size'] = len(sha_body)
        official_doc['assets'][1]['digest'] = sha_digest
        mirror_cached = select_release(official_doc, '0.4.119')
        mirror_cached['official_metadata'] = False
        mirror_cached['asset']['digest'] = None
        mirror_cached['checksum']['digest'] = None
        with tempfile.TemporaryDirectory() as directory:
            updater = ApplicationUpdates(directory, '0.4.119')
            updater.change(release=mirror_cached)
            opened = []
            def fake_open(req, *, timeout, extra_hosts=(), direct=False):
                opened.append((req.full_url, extra_hosts))
                if req.full_url == mirror_cached['checksum']['url']:
                    raise TimeoutError('github.com direct blocked')
                if req.full_url == updates.API_TAG + 'v0.4.120':
                    s = io.BytesIO(json.dumps(official_doc).encode()); s.headers = {}
                    return s
                if req.full_url.startswith(updates.MIRRORS[0]) and req.full_url.endswith('.sha256'):
                    return io.BytesIO(sha_body)
                if req.full_url.startswith(updates.MIRRORS[0]) and req.full_url.endswith('.zip'):
                    return io.BytesIO(payload)
                raise TimeoutError('unexpected url ' + req.full_url)
            with patch('backend.application_updates.has_configured_proxy', return_value=False), \
                 patch('backend.application_updates.local_https_proxy', return_value=False), \
                 patch.object(updater, '_open_url', side_effect=fake_open), \
                 patch.object(updates, 'unpack_package', side_effect=lambda pkg, folder, ver, sha: {'version': ver, 'sha256': sha, 'folder': str(folder)}):
                updater.download()
            self.assertEqual(updater.snapshot()['phase'], 'ready')
            self.assertIn((updates.API_TAG + 'v0.4.120', ()), opened)

    def test_replace_and_replace_directory_tolerate_stale_update_siblings(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            target_exe = root / '151500px-menu.exe'
            target_exe.write_bytes(b'old-exe')
            (root / '151500px-menu.exe.update-new').write_bytes(b'stale-tmp')
            source_exe = root / 'candidate.exe'
            source_exe.write_bytes(b'new-exe')
            replace(source_exe, target_exe)
            self.assertEqual(target_exe.read_bytes(), b'new-exe')

            target_dir = root / '_internal'
            target_dir.mkdir()
            (target_dir / 'old.dll').write_bytes(b'old')
            stale_old = root / '_internal.update-old'
            stale_old.mkdir()
            (stale_old / 'leftover.dll').write_bytes(b'leftover')
            stale_new = root / '_internal.update-new'
            stale_new.mkdir()
            (stale_new / 'partial.dll').write_bytes(b'partial')
            source_dir = root / 'stage_internal'
            source_dir.mkdir()
            (source_dir / 'new.dll').write_bytes(b'new')
            replace_directory(source_dir, target_dir)
            self.assertEqual((target_dir / 'new.dll').read_bytes(), b'new')
            self.assertFalse((target_dir / 'old.dll').exists())
            self.assertFalse(stale_old.exists())
            self.assertFalse(stale_new.exists())

    def test_stuck_installing_phase_recovers_on_startup(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            job_id = uuid.uuid4().hex
            job_dir = root / 'application-updates' / job_id
            job_dir.mkdir(parents=True)
            atomic_json(job_dir / 'job.json', {'new_version': '0.4.120'})
            atomic_json(job_dir / 'result.json', {'phase': 'waiting', 'message': '等待退出'})
            atomic_json(root / 'application-update.json', {
                'auto_check': True, 'phase': 'installing', 'job': job_id,
                'message': '正在退出后台', 'staged': {'folder': str(job_dir), 'version': '0.4.120', 'sha256': 'a' * 64},
            })
            # Case 1: New version IS running -> mark completed and drop staged.
            upgraded = ApplicationUpdates(root, '0.4.120')
            self.assertEqual(upgraded.snapshot()['phase'], 'completed')
            self.assertNotIn('staged', upgraded.snapshot())
            # Case 2: Old version restarted with dead helper -> mark error so user can retry.
            atomic_json(root / 'application-update.json', {
                'auto_check': True, 'phase': 'installing', 'job': job_id,
                'message': '正在退出后台',
            })
            with patch.object(ApplicationUpdates, '_helper_alive', return_value=False):
                recovered = ApplicationUpdates(root, '0.4.119')
            self.assertEqual(recovered.snapshot()['phase'], 'error')
            self.assertIn('未完成', recovered.snapshot()['message'])

    def test_update_helper_launch_prefers_desktop_explorer_and_passes_open_control(self):
        import backend.update_helper as helper
        with tempfile.TemporaryDirectory() as directory:
            target = Path(directory) / '151500px-menu.exe'
            target.write_bytes(b'exe')
            data = {'port': 15151, 'runtime': directory, 'headless': True, 'no_desktop': False, 'open_control': True}
            with patch('backend.update_helper.launch_via_desktop_explorer', return_value=True) as explorer, \
                 patch('backend.update_helper.subprocess.Popen') as popen:
                proc = helper.launch(target, data)
            explorer.assert_called_once()
            self.assertIn('--open-control', explorer.call_args.args[1])
            popen.assert_not_called()
            self.assertIsInstance(proc, helper._DesktopLaunched)

            with patch('backend.update_helper.launch_via_desktop_explorer', return_value=False), \
                 patch('backend.update_helper.subprocess.Popen', return_value=Mock()) as popen, \
                 patch.dict('os.environ', {'_MEIPASS2': 'stale', '_PYI_APPLICATION_HOME_DIR': 'stale'}):
                helper.launch(target, data)
            env = popen.call_args.kwargs['env']
            self.assertEqual(env['PYINSTALLER_RESET_ENVIRONMENT'], '1')
            self.assertNotIn('_MEIPASS2', env)
            self.assertNotIn('_PYI_APPLICATION_HOME_DIR', env)

    def test_apply_cleans_lingering_helpers_after_main_service_exits(self):
        from backend.update_helper import apply
        with tempfile.TemporaryDirectory() as directory:
            runtime = Path(directory)
            job_dir = runtime / 'application-updates' / uuid.uuid4().hex
            job_dir.mkdir(parents=True)
            app_dir = runtime / 'app'
            app_dir.mkdir()
            target = app_dir / '151500px-menu.exe'
            target.write_bytes(b'old')
            source = job_dir / '151500px-menu.exe'
            source.write_bytes(b'new')
            job = {
                'id': job_dir.name, 'runtime': str(runtime), 'old_sha256': sha256(target),
                'new_sha256': sha256(source), 'old_version': '0.4.119', 'new_version': '0.4.120',
                'pids': [123], 'port': 15163, 'headless': True, 'no_desktop': True, 'open_control': True,
            }
            health = io.BytesIO(json.dumps({
                'app': 'photoshop-menu', 'version': '0.4.120', 'executable': str(target), 'pid': 999, 'ready': True,
            }).encode())
            with patch('backend.update_helper.validate_job', return_value=(job, job_dir, target, source)), \
                 patch('backend.update_helper.open_processes', return_value=(SimpleNamespace(CloseHandle=Mock()), [1])), \
                 patch('backend.update_helper.wait_processes'), \
                 patch('backend.update_helper.wait_for_app_processes', return_value=[456]) as wait_helpers, \
                 patch('backend.update_helper.terminate_lingering_app_helpers', return_value=[456]) as kill_helpers, \
                 patch('backend.update_helper.executable_version', return_value='0.4.120'), \
                 patch('backend.update_helper.launch', return_value=SimpleNamespace(poll=lambda: None)), \
                 patch('backend.update_helper.build_opener', return_value=SimpleNamespace(open=Mock(return_value=health))):
                apply(job_dir / 'job.json')
            wait_helpers.assert_called_once()
            kill_helpers.assert_called_once()
            self.assertEqual(json.loads((job_dir / 'result.json').read_text('utf-8'))['phase'], 'completed')


