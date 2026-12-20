"""One explicit native execution channel; never a fallback for unknown UXP."""
import json
import logging
import secrets
import time
from .paths import ROOT, jsx_source


class UnconfirmedNativeReturn(ValueError):
    """The host returned without a matching invocation proof."""


def returned_result(value, request):
    """Validate identity only. The caller must also have observed a normal COM return."""
    try:
        if not isinstance(value,str) or len(value)>65536:return False
        result=json.loads(value)
        return (isinstance(result,dict) and type(result.get('schema')) is int and result['schema']==1 and
                result.get('phase') in ('completed','failed') and
                all(result.get(k)==request[k] for k in ('id','session','operation','token')))
    except (ValueError,KeyError,TypeError):return False


def run_with_receipt(application, folder, payload, source, placeholder):
    """Run exactly once. An empty BSTR is possible after a nested PS 24 COM read.

    The per-call nonce exists only in the script sent to this STA, never in
    the published request. Only a normal return from this invocation permits
    checking the second copy. A file alone cannot prove the script has exited.
    """
    nonce = secrets.token_hex(16)
    script = source.replace(placeholder, json.dumps(
        {**payload, 'exit_nonce': nonce}, ensure_ascii=True, allow_nan=False))
    returned = application.DoJavaScript(script)
    if not isinstance(returned, str) or returned != '':
        return returned

    identity = payload['id']
    path = folder / ('legacy-result-' + identity + '.json')
    for delay in (0, .01, .04, .1):
        if delay:
            time.sleep(delay)
        try:
            with path.open('r', encoding='utf-8-sig') as stream:
                raw = stream.read(65537)
            break
        except (FileNotFoundError, PermissionError):
            continue
    else:
        raise UnconfirmedNativeReturn('COM 返回空串且未读到原脚本的收据')
    if not returned_result(raw, payload) or json.loads(raw).get('exit_nonce') != nonce:
        raise UnconfirmedNativeReturn('COM 返回空串且原脚本收据身份不符')
    logging.warning('Photoshop COM returned empty string for %s, verified original invocation receipt', identity)
    return raw


def exit_proof(request, returned):
    if not returned_result(returned, request):
        raise UnconfirmedNativeReturn('原生脚本退出回执与请求不符')
    preflight = json.loads(returned).get('execution_exit') == {
        'engine': 'backend-preflight', 'not_started': True, 'exited': True}
    proof = {k: request[k] for k in ('id', 'session', 'operation', 'token')}
    proof.update(schema=1, exited=True, engine='standalone-extendscript')
    if preflight:
        proof.update(engine='backend-preflight', not_started=True)
    return proof


def publish_exit(folder, proof):
    """Publish only the exit proof. A file retry never calls Photoshop again."""
    from .settings import atomic_json
    path = folder / ('legacy-exited-' + proof['id'] + '.json')
    delays = (0, .04, .15, .4)
    for index, delay in enumerate(delays):
        if delay:
            time.sleep(delay)
        try:
            if path.exists():
                with path.open('r', encoding='utf-8-sig') as stream:
                    previous = json.loads(stream.read(4097))
                if previous != proof:
                    raise UnconfirmedNativeReturn('已有退出回执与原请求不符')
                return
            atomic_json(path, proof)
            return
        except OSError:
            if index+1 == len(delays):
                raise
            logging.warning('Retrying COM exit file only for %s (attempt %d)', proof['id'], index+1)


def invoke(application, folder, request, prepared):
    if any(prepared.get(k) != request.get(k) for k in ('id', 'session', 'operation')):
        raise ValueError('Legacy prepare identity mismatch')
    if prepared.get('token') != request.get('token') or prepared.get('phase') != 'prepared':
        raise ValueError('Legacy prepare authentication mismatch')
    value = {**request, 'folder':str(folder), 'prepared':prepared['prepared']}
    source = jsx_source(ROOT/'jsx/legacy_shape_preview.jsx')
    # JSON is inserted as data; ensure_ascii also escapes JS line separators.
    return run_with_receipt(application, folder, value, source, '__PS_MENU_LEGACY_REQUEST__')
