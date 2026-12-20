from unittest.mock import Mock, patch
from backend.com_call import ComCall, read_script
from backend.legacy_preview import UnconfirmedNativeReturn, exit_proof, publish_exit, run_with_receipt
from pathlib import Path
import json
import tempfile
import threading
import unittest


class ScriptReservationTests(unittest.TestCase):
    def test_read_conflict_fails_before_publication_and_releases_both_slots(self):
        entered, release = threading.Event(), threading.Event()
        reader = Mock()
        def read(script):
            entered.set()
            return release.wait(3)
        reader.DoJavaScript.side_effect = read
        first = ComCall('view', lambda: reader)
        future = first.submit(lambda app: read_script(app, 'read'))
        try:
            self.assertTrue(entered.wait(1))
            with self.assertRaisesRegex(RuntimeError, '未提交'):
                ComCall('native', object)
        finally:
            release.set()
        self.assertTrue(future.result(1))
        second = ComCall('native', object)
        self.assertEqual(second.submit(lambda app: 5).result(1), 5)

    def test_observers_do_not_enter_reserved_or_inflight_native_script(self):
        reader = Mock()
        writer = ComCall('native', object)
        def skip():
            with self.assertRaises(RuntimeError):
                read_script(reader, 'read')
            reader.DoJavaScript.assert_not_called()
            with self.assertRaisesRegex(RuntimeError, '视图连接'):
                ComCall('view', lambda: self.fail('Must not attach during native execution'))
        try:
            skip()
            writer.submit(lambda _: skip()).result(1)
        finally:
            writer.close()
        reader.DoJavaScript.side_effect = [ValueError(), 'ready']
        with self.assertRaises(ValueError):
            read_script(reader, 'read')
        self.assertEqual(read_script(reader, 'read'), 'ready')


class NativeReceiptTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.request = dict(id='b'*32, session='session', operation='set_label', token='secret')
        self.receipt = self.folder / ('legacy-result-'+self.request['id']+'.json')
        self.exit = self.folder / ('legacy-exited-'+self.request['id']+'.json')
        self.app = Mock()
        self.identity = dict(self.request, schema=1, phase='completed', result={'verified': True})

    def run_once(self):
        value = run_with_receipt(self.app, self.folder, self.request, 'PAYLOAD', 'PAYLOAD')
        return exit_proof(self.request, value)

    def test_empty_bstr_requires_normal_return_and_invocation_specific_evidence(self):
        def invoke(script):
            fields = json.loads(script)
            self.assertNotIn('exit_nonce', self.request)
            self.receipt.write_text(json.dumps(dict(self.identity,exit_nonce=fields['exit_nonce'])), 'utf-8-sig')
            self.assertFalse(self.exit.exists())
            return ''
        self.app.DoJavaScript.side_effect = invoke
        proof = self.run_once()
        self.assertTrue(proof['exited'])
        self.assertNotIn('result', proof)
        self.assertFalse(self.exit.exists())
        self.app.DoJavaScript.side_effect = None
        self.app.DoJavaScript.return_value = ''
        with self.assertRaises(UnconfirmedNativeReturn):
            self.run_once()  # Previous receipt has the same id but the wrong invocation.
        self.assertEqual(self.app.DoJavaScript.call_count, 2)

    def test_missing_corrupt_oversized_wrong_or_incomplete_receipts_never_unlock(self):
        self.app.DoJavaScript.return_value = ''
        bad = [None,'{','[]','x'*65537]
        base = dict(self.identity, exit_nonce='one')
        for key in ('id','operation','session','token','exit_nonce','phase','schema'):
            bad.append(json.dumps({**base,key:True if key=='schema' else 'other'}))
        with patch('backend.legacy_preview.secrets.token_hex',return_value='one'), patch('backend.legacy_preview.time.sleep'):
            for raw in bad:
                if raw is not None:
                    self.receipt.write_text(raw,'utf8')
                with self.assertRaises(UnconfirmedNativeReturn):
                    self.run_once()
        self.assertFalse(self.exit.exists())
        self.assertEqual(self.app.DoJavaScript.call_count, len(bad))

    def test_no_recovery_on_exception_or_conflicting_nonempty_return(self):
        for value in (None, 'invalid', json.dumps(dict(self.identity,id='other')), OSError('COM')):
            def invoke(script):
                self.receipt.write_text(json.dumps(dict(self.identity,exit_nonce=json.loads(script)['exit_nonce'])), 'utf8')
                if isinstance(value, OSError):
                    raise value
                return value
            self.app.DoJavaScript.side_effect = invoke
            with self.assertRaises((UnconfirmedNativeReturn,OSError)):
                self.run_once()
        self.assertFalse(self.exit.exists())
        self.assertEqual(self.app.DoJavaScript.call_count,4)

    def test_only_exit_file_is_retried_and_conflicts_are_not_replaced(self):
        self.app.DoJavaScript.return_value = json.dumps(self.identity)
        proof = self.run_once()
        from backend.settings import atomic_json
        writes = []
        def publish(path, data):
            writes.append(path)
            if len(writes)==1:
                raise PermissionError()
            atomic_json(path, data)
        with patch('backend.settings.atomic_json', side_effect=publish):
            publish_exit(self.folder, proof)
            publish_exit(self.folder, proof)
        self.assertEqual(writes, [self.exit,self.exit])
        self.assertEqual(json.loads(self.exit.read_text('utf8')), proof)
        with self.assertRaises(UnconfirmedNativeReturn):
            publish_exit(self.folder, dict(proof,session='changed'))
        self.assertEqual(json.loads(self.exit.read_text('utf8')), proof)
        self.app.DoJavaScript.assert_called_once()
