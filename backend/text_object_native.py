"""Native PDF generation under the durable UXP reservation, never a retry path."""
from contextlib import ExitStack, contextmanager
import hashlib
import json
from io import BytesIO
import logging
import math
import os
from pathlib import Path
import re
import secrets
from threading import Event, Thread
import time
from pypdf import PdfReader, PdfWriter
from pypdf.errors import PyPdfError
from pypdf.generic import NameObject, RectangleObject
from . import text_object
from .paths import ROOT, jsx_source
from .settings import atomic_json


def crop_pdf(source,bounds,canvas,workspace=None):
    reader=PdfReader(BytesIO(source),strict=True)
    if reader.is_encrypted or len(reader.pages)!=1:
        raise ValueError('需要单页未加密的 Photoshop PDF')
    writer=PdfWriter(clone_from=reader)
    page=writer.pages[0]
    media=page.mediabox
    if page.rotation or float(page.user_unit)!=1:
        raise ValueError('Photoshop PDF 页面坐标无法核对')
    width,height=float(media.width),float(media.height)
    fit=1
    if workspace is None:
        w,h,dpi=canvas['width'],canvas['height'],canvas['resolution']
    else:
        if (not isinstance(workspace,list) or len(workspace)!=3 or
                any(type(n) not in (int,float) or not math.isfinite(n) or not 0<n<=300000 for n in workspace)):
            raise ValueError('文字排版工作区尺寸无效')
        w,h,dpi=workspace
        while canvas['width']*fit>w or canvas['height']*fit>h:
            fit/=2
            if fit<1/524288:raise ValueError('文字源与工作区比例超出范围')
    scale=72/dpi
    if (abs(width-w*scale)>.02 or abs(height-h*scale)>.02 or
            any(abs(a-b)>.02 for a,b in zip(map(float,page.cropbox),map(float,media)))):
        raise ValueError('Photoshop PDF 尺寸与排版画布不一致')
    left,top,right,bottom=bounds
    horizontal,vertical=width/w*fit,height/h*fit
    x=float(media.left)+left*horizontal
    y=float(media.top)-bottom*vertical
    # Undo the scratch layer's power-of-two scale in vector coordinates.
    # Its top left is the source origin even on a larger destination canvas.
    ratio=dpi/canvas['resolution']/fit
    page.add_transformation((ratio,0,0,ratio,-x*ratio,-y*ratio))
    rect=(0,0,(right-left)*horizontal*ratio,(bottom-top)*vertical*ratio)
    for box in ('/MediaBox','/CropBox','/ArtBox','/BleedBox','/TrimBox'):
        page[NameObject(box)]=RectangleObject(rect)
    output=BytesIO()
    writer.write(output)
    data=output.getvalue()
    if not 100<=len(data)<=16777216:raise ValueError('紧凑文字 PDF 超出允许的大小')
    return data


def _locked_pdf_bytes(path, handles, expected_size=None):
    from win32con import FILE_SHARE_READ, GENERIC_READ, OPEN_EXISTING
    from win32file import CreateFile, GetFileSize, ReadFile

    # Both Photoshop and the backend can read the staged file during placement.
    # Keep it protected against writes or replacement until native readback ends.
    handle=CreateFile(str(path),GENERIC_READ,FILE_SHARE_READ,None,OPEN_EXISTING,0,None)
    handles.callback(handle.Close)
    size=GetFileSize(handle)
    if not 100<=size<=16777216 or expected_size is not None and size!=expected_size:
        raise ValueError('Photoshop PDF 导出大小不一致')
    _,data=ReadFile(handle,size)
    if len(data)!=size or not data.startswith(b'%PDF-'):
        raise ValueError('Photoshop PDF 导出格式不一致')
    return data


def locked_pdf_digest(path, handles, expected_size=None):
    return hashlib.sha256(_locked_pdf_bytes(path,handles,expected_size)).hexdigest()


def _expand_xmp_seconds(data, start, xmp_start, size, masked, trailer_start):
    """Account for the extra clock bytes in a classic, single-section PS PDF."""
    header=data[start:xmp_start]
    length=re.search(rb'/Length\s+(\d+)(?=[\s/>])',header)
    if not length or length[1]!=str(size).encode() or header.count(b'/Length')!=1:
        raise ValueError('分组 PDF 的 XMP 长度不明确')
    prefix=header[:length.start(1)]+str(len(masked)).encode()+header[length.end(1):]
    delta=len(prefix)+len(masked)-len(header)-size
    # Offset changes must be exactly the result of the XMP expansion. Keep
    # object ordering, generation numbers, free entries and all other bytes.
    tail=data[trailer_start:]
    pointer=re.search(rb'startxref\s+(\d+)\s+%%EOF\s*\Z',tail)
    if not pointer or b'/Prev' in tail or b'/XRefStm' in tail or len(pointer[1])>10:
        raise ValueError('分组 PDF 交叉引用格式无法核对')
    offset=int(pointer[1])
    table=data[offset:trailer_start]
    rows=table.splitlines(keepends=True)
    if (offset<=xmp_start+size or len(rows)<3 or rows[0].strip()!=b'xref' or
            rows[1].split()!=[b'0',str(len(rows)-2).encode()]):
        raise ValueError('分组 PDF 交叉引用表不完整')
    for i in range(2,len(rows)):
        entry=re.fullmatch(rb'(\d{10}) (\d{5}) ([nf])\s*',rows[i])
        if not entry:
            raise ValueError('分组 PDF 交叉引用条目无效')
        if entry[3]==b'f':
            continue
        pos=int(entry[1])
        obj=b'%d %d obj'%(i-2,int(entry[2]))
        if (pos>=offset or start<pos<xmp_start+size or not data.startswith(obj,pos)):
            raise ValueError('分组 PDF 对象位置不匹配')
        if pos>start:
            rows[i]=b'%010d'%(pos+delta)+rows[i][10:]
    tail=tail[:pointer.start(1)]+str(offset+delta).encode()+tail[pointer.end(1):]
    return b''.join((data[:start],prefix,masked,data[xmp_start+size:offset],*rows,tail))


def _embedded_payload_digest(data):
    """Hash the entire PS-encoded PDF except its document IDs and creation clocks."""
    reader=PdfReader(BytesIO(data),strict=True)
    if reader.is_encrypted or len(reader.pages)!=1:
        raise ValueError('分组 PDF 不是可核对的单页矢量文件')
    root=reader.trailer['/Root']
    metadata_ref=root.raw_get('/Metadata')
    metadata=metadata_ref.get_object()
    if metadata.get('/Subtype')!='/XML' or '/Filter' in metadata:
        raise ValueError('分组 PDF 元数据编码无法核对')
    xmp=metadata.get_data()
    start=reader.xref[metadata_ref.generation][metadata_ref.idnum]
    xmp_start=data.index(xmp,start)
    if not xmp or xmp_start-start>512 or not data[xmp_start+len(xmp):].lstrip(b'\r\n').startswith(b'endstream'):
        raise ValueError('分组 PDF 的 XMP 对象边界不匹配')
    def mask_unique(block,pattern,clock=False):
        def replace(match):
            value=match[2]
            # Photoshop writes whole minutes without ":00" in the three XMP
            # dates. Reference and final placement may straddle that second.
            if clock and re.fullmatch(rb'\d{4}-\d\d-\d\dT\d\d:\d\d(?:Z|[+-]\d\d:\d\d)',value):
                value+=b':00'
            return match[1]+b'0'*len(value)+match[3]
        masked,count=re.subn(pattern,replace,block)
        if count!=1:raise ValueError('分组 PDF 的时间或文件标识字段不明确')
        return masked
    masked=xmp
    for tag in (b'xmp:CreateDate',b'xmp:ModifyDate',b'xmp:MetadataDate'):
        masked=mask_unique(masked,rb'(<'+tag+rb'>)([0-9:T.+Z-]{19,35}|\d{4}-\d\d-\d\dT\d\d:\d\dZ)(</'+tag+rb'>)',clock=True)
    for tag in (b'xmpMM:DocumentID',b'xmpMM:InstanceID'):
        masked=mask_unique(masked,rb'(<'+tag+rb'>uuid:)([0-9a-fA-F-]{36})(</'+tag+rb'>)')
    info_ref=reader.trailer.raw_get('/Info')
    info_start=reader.xref[info_ref.generation][info_ref.idnum]
    info_end=data.index(b'endobj',info_start)
    info=data[info_start:info_end]
    for key in (b'CreationDate',b'ModDate'):
        info=mask_unique(info,rb'(/'+key+rb'\(D:)([0-9\x27+Z-]{14,24})(\))')
    trailer_start=data.rindex(b'trailer',0,data.rindex(b'startxref'))
    trailer=mask_unique(data[trailer_start:],rb'(/ID\[<)([a-fA-F0-9]{32}><[a-fA-F0-9]{32})(>\])')
    result=bytearray(data)
    result[info_start:info_end]=info
    result[trailer_start:]=trailer
    if len(masked)==len(xmp):
        result[xmp_start:xmp_start+len(xmp)]=masked
    else:
        result=_expand_xmp_seconds(result,start,xmp_start,len(xmp),masked,trailer_start)
    return hashlib.sha256(result).hexdigest()


def _read_pdf_marker(request,stop):
    # Windows can expose Photoshop's renamed marker before the first open is
    # allowed. Wait only for read access, never retry parsing or publishing.
    deadline=time.monotonic()+.25
    while not stop.is_set():
        try:
            with request.open('rb') as source:
                raw=source.read(4097)
        except PermissionError:
            if time.monotonic()>=deadline:raise
            stop.wait(.005)
            continue
        if len(raw)>4096:raise ValueError('Oversized PDF marker')
        return json.loads(raw.decode('utf-8-sig'))
    return None


def _hash_placed_pdf(folder, identity, nonce, stop, suffix='render', canvas=None):
    # Photoshop exports the placed content inside its existing undo step.
    # The COM caller is blocked until that step returns, so hash on a separate
    # local thread and hold the read-only file lease until COM exits.
    request_id=identity['id']
    suffixes=(suffix,) if isinstance(suffix,str) else suffix
    references={}
    try:
        with ExitStack() as handles:
            for stage in suffixes:
                prefix='text-object-hash-' if stage=='render' else f'text-object-{stage}-hash-'
                request=folder/(prefix+'request-'+request_id+'.json')
                response=folder/(prefix+'response-'+request_id+'.txt')
                while not request.is_file():
                    if stop.wait(.005):return
                if response.exists():return
                value=_read_pdf_marker(request,stop)
                if not isinstance(value,dict) or stop.is_set():return
                expected={**identity,'schema':1,'nonce':nonce}
                size=value.get('size')
                group=stage.startswith('group-') and canvas is not None
                fields={'size','bounds','workspace'} if group else {'size'}
                if (set(value)!=set(expected)|fields or any(value[k]!=v for k,v in expected.items()) or
                        type(size) is not int or not 100<=size<=16777216):
                    return
                path=folder/f'text-object-{stage}-{request_id}.pdf'
                if group:
                    final_size,digest=_crop_and_lease(path,canvas,value['bounds'],size,handles,value['workspace'])
                else:
                    data=_locked_pdf_bytes(path,handles,size)
                    digest=hashlib.sha256(data).hexdigest()
                if stage.startswith(('reference-','render-')):
                    kind,index=stage.split('-')
                    try:
                        content=_embedded_payload_digest(data)
                        if kind=='reference':references[index]=content
                        elif references.get(index)!=content:digest='mismatch'
                    except (KeyError,ValueError,PyPdfError):
                        digest='unverifiable'
                temporary=response.with_suffix('.tmp')
                with temporary.open('x',encoding='ascii') as stream:
                    stream.write(f'{request_id}|{nonce}|{size}|{digest}'+(f'|{final_size}' if group else ''))
                temporary.rename(response)
            stop.wait()
    except Exception as error:
        logging.warning('Placed PDF digest worker request=%s stage=%s error=%s code=%s',
                        request_id,stage,type(error).__name__,getattr(error,'winerror',None))


@contextmanager
def hash_worker(folder, identity, nonce, suffix='render',canvas=None):
    stop=Event()
    worker=Thread(target=_hash_placed_pdf,args=(folder,identity,nonce,stop,suffix,canvas),name='photoshop-pdf-digest',daemon=True)
    worker.start()
    try:
        yield
    finally:
        stop.set()
        worker.join()


def _crop_and_lease(pdf, canvas, bounds, size, handles,workspace=None):
    if bounds is not None or workspace is not None:
        crop=text_object.page_bounds(bounds,canvas) if bounds is not None else [0,0,canvas['width'],canvas['height']]
        with ExitStack() as exported:
            data=_locked_pdf_bytes(pdf,exported,size)
            compact=crop_pdf(data,crop,canvas,workspace)
        temporary=pdf.with_suffix('.crop.tmp')
        with temporary.open('xb') as stream:stream.write(compact)
        temporary.replace(pdf)
        size=len(compact)
    return size,locked_pdf_digest(pdf,handles,size)


def _crop_inside_call(folder, identity, nonce, stop, canvas, original_digest):
    """Read the native export and hold both PDF leases until COM returns."""
    request_id=identity['id']
    request=folder/f'text-object-crop-request-{request_id}.json'
    response=folder/f'text-object-crop-response-{request_id}.txt'
    staging=response.with_suffix('.tmp')
    while not request.is_file():
        if stop.wait(.005):return
    expected={**identity,'schema':1,'nonce':nonce}
    try:
        if stop.is_set() or response.exists() or staging.exists():return
        value=_read_pdf_marker(request,stop)
        if not isinstance(value,dict) or stop.is_set():return
        size=value.get('size')
        if (set(value) not in (set(expected)|{'size','bounds'},set(expected)|{'size','bounds','workspace'}) or any(value[k]!=v for k,v in expected.items()) or
                type(size) is not int or not 100<=size<=16777216):
            return
    except (TypeError,ValueError,OSError,AttributeError):
        return

    with ExitStack() as handles:
        original='-'
        try:
            started=time.monotonic()
            if original_digest:
                original=locked_pdf_digest(folder/f'text-object-before-{request_id}.pdf',handles)
                if original!=original_digest:raise ValueError('嵌入 PDF 原稿校验不一致')
            pdf=folder/f'text-object-{request_id}.pdf'
            final_size,digest=_crop_and_lease(pdf,canvas,value['bounds'],size,handles,value.get('workspace'))
            payload=f'{final_size}|{digest}|{original}|{round((time.monotonic()-started)*1000)}'
        except FileExistsError:
            payload='collision'
        except Exception as error:
            logging.warning('Native PDF crop request=%s error=%s code=%s',
                            request_id,type(error).__name__,getattr(error,'winerror',None))
            payload='failed'
        if stop.is_set():return
        try:
            with staging.open('x',encoding='ascii') as stream:
                stream.write(f'{request_id}|{nonce}|{size}|{payload}')
            # Unlike replace(), Windows rename preserves a pre-existing receipt.
            staging.rename(response)
        except OSError:
            return
        stop.wait()


@contextmanager
def crop_worker(folder, identity, nonce, canvas, original_digest):
    stop=Event()
    worker=Thread(target=_crop_inside_call,args=(folder,identity,nonce,stop,canvas,original_digest),
                  name='photoshop-pdf-crop',daemon=True)
    worker.start()
    try:
        yield
    finally:
        stop.set()
        worker.join()


def invoke(application,folder,request,prepared,model,xmp,progress=None):
    from pywintypes import error as WindowsFileError

    if (request.get('command')!='text.object' or prepared.get('phase')!='prepared' or
            any(prepared.get(k)!=request.get(k) for k in ('id','session','operation','token'))):
        raise ValueError('文字对象执行身份不一致')
    if text_object.read(xmp)!=model:raise ValueError('文字对象源与显示草稿不一致')
    value={**request,'folder':str(folder),'prepared':prepared['prepared'],'source':model,'xmp':xmp}
    source=jsx_source(ROOT/'jsx/text_object.jsx').replace('__PS_MENU_TEXT_HASH_HELPER__',jsx_source(ROOT/'jsx/text_object_sha256.jsx'))
    def run(payload):
        from .legacy_preview import run_with_receipt
        return run_with_receipt(application, folder, payload, source, '__PS_MENU_TEXT_OBJECT_REQUEST__')
    identity={key:request[key] for key in ('id','session','operation','token')}
    if value['prepared'].get('plain_conversion') is not None:
        if progress:progress('正在核对原对象并转换文字层')
        nonce=secrets.token_hex(16)
        with hash_worker(folder,identity,nonce,'before'),hash_worker(folder,identity,nonce,'rollback'):
            return run({**value,'native_hash_nonce':nonce})
    if 'split_sources' in request:
        if progress:progress('正在生成分组文字 PDF')
        count=len(request['split_sources'])
        if not 2<=count<=64:raise ValueError('文字对象分组数量无效')
        stages=['before']
        for i in range(count):stages.extend((f'group-{i}',f'reference-{i}'))
        stages.extend(['before-split',*(f'render-{i}' for i in range(count))])
        nonce=secrets.token_hex(16)
        with hash_worker(folder,identity,nonce,stages,model['canvas']),hash_worker(folder,identity,nonce,'rollback'):
            return run({**value,'native_hash_nonce':nonce})
    if prepared['prepared'].get('render_finished_ms') is not None or model['schema']==3 or prepared['prepared'].get('external_text_bounds'):
        label='表格' if model['schema']==3 else '文字'
        pdf=folder/('text-object-'+request['id']+'.pdf')
        with ExitStack() as handles:
            try:
                digest=locked_pdf_digest(pdf,handles)
                expected=prepared['prepared'].get('vector_pdf_sha256')
                if expected is not None and digest!=expected:
                    raise ValueError(label+' PDF 在置入前发生变化')
                value['prepared']={**value['prepared'],'vector_pdf_sha256':digest,'locked_pdf_size':pdf.stat().st_size}
            except (ValueError,OSError,WindowsFileError) as error:
                failed={**{key:request[key] for key in ('id','session','operation','token')},'schema':1,
                        'phase':'failed','error':str(error),'not_executed':True,'result_unknown':False,
                        'execution_exit':{'engine':'backend-preflight','not_started':True,'exited':True}}
                atomic_json(folder/('legacy-result-'+request['id']+'.json'),failed)
                return json.dumps(failed)
            if progress:progress('正在替换'+label+'内容' if prepared['prepared']['kind']=='smart-object' else '正在置入'+label+' PDF')
            nonce=secrets.token_hex(16)
            handles.enter_context(hash_worker(folder,identity,nonce))
            if prepared['prepared'].get('before_render'):
                handles.enter_context(hash_worker(folder,identity,nonce,'before'))
                handles.enter_context(hash_worker(folder,identity,nonce,'rollback'))
            return run({**value,'native_hash_nonce':nonce})
    if progress:progress('正在生成文字 PDF')
    if model['schema']!=1 or request.get('object_proof') is True:return run(value)
    if os.environ.get('PX_MENU_NATIVE_PDF_INLINE_TRIAL','1')!='0' and not value['prepared'].get('legacy_vector_trial'):
        nonce=secrets.token_hex(16)
        original_digest=value['prepared'].get('before_render')
        with ExitStack() as handles:
            handles.enter_context(crop_worker(folder,identity,nonce,model['canvas'],original_digest))
            handles.enter_context(hash_worker(folder,identity,nonce))
            if original_digest:
                handles.enter_context(hash_worker(folder,identity,nonce,'rollback'))
            return run({**value,'render_stage':'inline','native_hash_nonce':nonce})
    receipt=run({**value,'render_stage':'prepare'})
    rendered=json.loads(receipt)
    if rendered.get('schema')!=1 or any(rendered.get(key)!=expected for key,expected in identity.items()):
        raise RuntimeError('导出的 Photoshop PDF 执行身份不一致')
    if rendered.get('phase')=='failed':return receipt
    if (rendered.get('phase')!='rendered' or not isinstance(rendered.get('stamp'),str) or
            not 0<len(rendered['stamp'])<=3*1024*1024):
        raise RuntimeError('Photoshop PDF 导出状态未确认')
    start=time.monotonic()
    pdf=folder/('text-object-'+request['id']+'.pdf')
    original_digest=value['prepared'].get('before_render')
    with ExitStack() as handles:
        try:
            if original_digest:
                original=folder/('text-object-before-'+request['id']+'.pdf')
                digest=locked_pdf_digest(original,handles)
                if digest!=original_digest:
                    raise ValueError('矢量内容已在外部改变，原对象未更新')
                rendered['original_sha256']=digest
            size=rendered.get('pdf_size')
            if value['prepared'].get('legacy_vector_trial'):
                if rendered.get('legacy_source_only') is not True or pdf.exists():
                    raise ValueError('历史文字生成身份不一致')
                from .legacy_list_pdf import local_outlines,render_verified
                if not original_digest:raise ValueError('历史对象缺少可核对的原始 PDF')
                original_model=text_object.read(value['prepared']['before_xmp'])
                def read_font(font,letters,pairs):
                    directory=Path(application.Path)/'Required/PDFL/Resource/Fonts'
                    return local_outlines(font,letters,pairs,directory)
                def mixed_page(data,previous,changed):
                    from .legacy_mixed_pdf import reflow
                    return reflow(data,previous,changed,Path(application.Path)/'Required/PDFL/Resource/Fonts')
                generated=render_verified(original.read_bytes(),original_model,model,original_digest,read_font,mixed_page)
                replacement=pdf.with_suffix('.legacy.tmp')
                with replacement.open('xb') as stream:stream.write(generated)
                replacement.rename(pdf)
                rendered.update(pdf_size=len(generated),bounds=None,font_fallbacks=[])
            elif type(size) is not int or not 100<=size<=16777216 or pdf.stat().st_size!=size:
                raise ValueError('Photoshop PDF 导出大小不一致')
            rendered['pdf_size'],rendered['pdf_sha256']=_crop_and_lease(
                pdf,model['canvas'],rendered['bounds'],rendered['pdf_size'],handles)
        except FileExistsError:
            raise
        except (OSError,ValueError,PyPdfError,WindowsFileError) as error:
            rejected={**identity,'schema':1,'phase':'failed','error':str(error),'not_executed':True,'result_unknown':False}
            atomic_json(folder/('legacy-result-'+request['id']+'.json'),rejected)
            return json.dumps(rejected)
        rendered['compact_ms']=round((time.monotonic()-start)*1000)
        nonce=secrets.token_hex(16)
        handles.enter_context(hash_worker(folder,identity,nonce))
        if original_digest:
            handles.enter_context(hash_worker(folder,identity,nonce,'rollback'))
        if progress:progress('正在置入文字 PDF')
        return run({**value,'render_stage':'place','rendered':rendered,'native_hash_nonce':nonce})
