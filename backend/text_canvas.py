"""Bounded, read-only original canvas from the optional Photoshop Generator plug-in."""
import asyncio
import json
import logging
import mmap
import os
import secrets
import time
from dataclasses import dataclass
from pathlib import Path

from .paths import ROOT
from .plugin_data_watcher import PluginDataWatcher
from .settings import atomic_json


class CanvasUnavailable(RuntimeError):
    def __init__(self, message, *, state='failed', history=None):
        super().__init__(message)
        self.state=state
        self.history=history


class CanvasTargetChanged(CanvasUnavailable):
    def __init__(self):
        super().__init__('画布目标或历史已改变；已保留草稿，请重新读取文字', state='stale')


def connection(runtime, hwnd):
    if os.name!='nt' or not hwnd:return None
    import win32api, win32process
    folder = Path(runtime) / 'text-canvas'
    try:
        ready = json.loads((folder/'ready.json').read_text('utf-8'))
        token = (folder/'pairing').read_text('ascii')
        if (ready['version'] not in (1,2,3,4) or ready['token'] != token or len(token) != 32
                or win32process.GetWindowThreadProcessId(hwnd)[1] != ready['photoshopPid']):
            return None
        def executable(pid):
            # Windows 10 and later need only query access when no module handle is supplied.
            handle = win32api.OpenProcess(0x1000,False,pid)
            try:return Path(win32process.GetModuleFileNameEx(handle,0))
            finally:handle.Close()
        host=executable(ready['photoshopPid']).resolve()
        node=executable(ready['pid']).resolve()
        if host.name.lower()=='photoshop.exe' and node.name.lower()=='node.exe':
            try:
                if node.is_relative_to(host.parent):
                    return ready
            except ValueError:
                pass
    except (OSError,ValueError,TypeError,KeyError,win32api.error):
        pass
    return None


def _mapping(identity,image):
    memory=mmap.mmap(-1,len(image),tagname='Local\\151500px-menu-canvas-'+identity)
    try:memory.write(image)
    except BaseException:memory.close();raise
    return memory


def _legacy_text_frame(geometry,width,height):
    kind,*fields=geometry.split('|')
    if len(fields)!=8:return None
    try:x,y,w,h,em,r,g,b=map(float,fields)
    except ValueError:return None
    import math
    if not all(map(math.isfinite,(x,y,w,h,em,r,g,b))) or em<=0:return None
    if kind=='box' and w>0 and h>0:
        box=[x/width,y/height,(x+w)/width,(y+h)/height]
    elif kind=='point':
        box=[x/width,(y-em)/height,(max(x,width)+em)/width,max(y+em,height)/height]
    else:return None
    frame={'box':box,'wrap':kind=='box','em':em/height,'color':[max(0,min(255,int(c+.5))) for c in (r,g,b)]}
    return frame if valid_text_frame(frame) else None


async def _legacy_empty_background(bridge,identity,target,data):
    history=data.get('history')
    trace=data.get('trace',{})
    width,height=trace.get('source_width'),trace.get('source_height')
    if (type(history) is not int or data.get('doc')!=target['document_id'] or data.get('layer')!=target['active_layer_id'] or
            type(width) is not int or type(height) is not int or not (width>0 and height>0 and width*height<=100000000)):
        return None
    proof={'doc':target['document_id'],'layer':target['active_layer_id'],'history':history,'width':width,'height':height}
    script=(ROOT/'jsx/text_canvas_empty.jsx').read_text('utf-8')
    geometry=(ROOT/'generator/text-canvas/text-geometry.jsx').read_text('utf-8').strip()
    script=script.replace('__CANVAS_TARGET__',json.dumps(proof)).replace('__TEXT_GEOMETRY__',geometry)
    def inspect():
        from .com_call import ComCall, read_script
        if bridge.busy:return 'unsupported'
        call = ComCall.isolated('view', timeout=.75)
        return call.submit(lambda app: 'unsupported' if bridge.busy else str(read_script(app, script))).result(timeout=2)
    try:value=await asyncio.to_thread(inspect)
    except Exception:
        logging.debug('Legacy empty text canvas could not be verified',exc_info=True)
        return None
    if value=='stale':raise CanvasTargetChanged()
    if not value.startswith('empty|'):return None
    scale=min(1,2048/max(width,height))
    w,h=(max(1,int(size*scale+.5)) for size in (width,height))
    image=_mapping(identity,bytes(w*h*4))
    return image,{'mapping':identity,'width':w,'height':h,'history':history,'background':True,
                  'source_width':width,'source_height':height,'box':None,
                  'text_frame':_legacy_text_frame(value[6:],width,height)}


async def read(runtime, hwnd, target, *, background=False, trace=None, legacy_bridge=None, installed=False):
    ready = connection(runtime,hwnd)
    if not ready:
        message=('画布读取组件已安装但未连接：请在 Photoshop「编辑 → 首选项 → 增效工具」勾选「启用生成器」并重启 PS（正文仍可直接编辑）'
                 if installed else '当前 Photoshop 尚未连接画布读取组件；关闭 PS 后后台会自动安装（正文仍可直接编辑）')
        raise CanvasUnavailable(message,state='limited')
    if background and ready['version']<2:
        raise CanvasUnavailable('请更新画布读取组件后重开 Photoshop',state='limited')
    folder = Path(runtime)/'text-canvas'
    identity = secrets.token_hex(16)
    request = folder/('read-'+identity+'.json')
    result = folder/(identity+'.json')
    rgba = folder/(identity+'.rgba')
    bgra = folder/(identity+'.bgra')
    request_bgra = ready['version'] >= 4
    atomic_json(request,{'session':ready['session'],'token':ready['token'],'id':identity,
                         'doc':target['document_id'],'layer':target['active_layer_id'],'background':background,'expires':int(time.time()*1000)+12000,
                         **({'pixel_format':'bgra'} if request_bgra else {})})
    if trace:logging.info('Typeset epoch=%s request=%s generator request=%s stage=published',*trace,identity)
    started=time.monotonic()
    deadline=started+13
    with PluginDataWatcher(folder) as changes:
        while not result.is_file():
            remaining=deadline-time.monotonic()
            if remaining<=0:
                atomic_json(folder/(identity+'-unknown.json'),{'id':identity,'session':ready['session'],'phase':'unknown',
                                                               'elapsed_ms':round((time.monotonic()-started)*1000)})
                logging.info('Typeset generator request=%s stage=receipt outcome=unknown elapsed_ms=%d',identity,(time.monotonic()-started)*1000)
                raise CanvasUnavailable('背景读取未获回执，已保留原读取记录')
            await asyncio.to_thread(changes.wait,min(.015,remaining))
    try:
        data=json.loads(result.read_text('utf-8'))
        if data.get('session')!=ready['session'] or data.get('id')!=identity:
            raise RuntimeError('画布回执身份不符')
        if connection(runtime,hwnd)!=ready:raise CanvasTargetChanged()
        trace=data.get('trace')
        if isinstance(trace,dict):
            metrics={key:value for key,value in trace.items() if key in
                     ('source_width','source_height','layers','identity_ms','tree_ms','geometry_ms','pixels_ms','pack_ms','publish_ms','total_ms')
                     and type(value) in (int,float) and 0<=value<=1000000}
        else:metrics={}
        logging.info('Typeset generator request=%s stage=receipt elapsed_ms=%d metrics=%s',identity,(time.monotonic()-started)*1000,metrics)
        if data.get('error'):
            if data.get('error_code')=='target':raise CanvasTargetChanged()
            if (background and legacy_bridge is not None and ready['version']<4 and
                    data['error']=='Error: 画布边界属性无效'):
                transparent=await _legacy_empty_background(legacy_bridge,identity,target,{**data,'trace':metrics})
                if transparent:
                    if connection(runtime,hwnd)!=ready:
                        transparent[0].close()
                        raise CanvasTargetChanged()
                    logging.info('Typeset generator request=%s stage=empty-background-verified',identity)
                    return transparent
            history=data.get('history') if data.get('doc')==target['document_id'] and data.get('layer')==target['active_layer_id'] else None
            raise CanvasUnavailable(data['error'],state='limited' if data.get('error_code')=='limited' or type(history) is int else 'failed',history=history)
        pixel_format=data.get('pixel_format','rgba')
        if pixel_format not in ('rgba','bgra') or (pixel_format=='bgra' and not request_bgra):
            raise RuntimeError('画布像素格式无效')
        pixels=bgra if pixel_format=='bgra' else rgba
        w,h=data.get('width'),data.get('height')
        limit=2048 if background else 640
        if (data.get('doc')!=target['document_id'] or data.get('layer')!=target['active_layer_id']
                or data.get('background',False) is not background
                or type(w) is not int or type(h) is not int or not 1<=w<=limit or not 1<=h<=limit
                or pixels.stat().st_size!=w*h*4 or type(data.get('history')) is not int):
            raise RuntimeError('画布会话、目标或尺寸已改变')
        size=w*h*4
        memory=mmap.mmap(-1,size,tagname='Local\\151500px-menu-canvas-'+identity)
        try:
            with pixels.open('rb',buffering=0) as stream:
                if stream.readinto(memory)!=size or stream.read(1):raise RuntimeError('画布像素数据不完整')
        except BaseException:
            memory.close()
            raise
        box=data.get('box') if background else None
        frame=data.get('text_frame') if background else None
        return memory,{'mapping':identity,'width':w,'height':h,'history':data['history'],'background':background,
                       **({'pixel_format':'bgra'} if pixel_format=='bgra' else {}),
                       **{key:metrics[key] for key in ('source_width','source_height') if key in metrics},
                       'box':box if valid_box(box) else None,'text_frame':frame if valid_text_frame(frame) else None}
    finally:
        for path in (rgba,bgra,request,result):path.unlink(missing_ok=True)


@dataclass(frozen=True)
class CanvasFrame:
    identity: str
    target: dict
    history: int
    document: list
    info: dict
    pixels: bytes


def _reference_sizes(sw,sh):
    longest=max(sw,sh)
    scale=min(1,1024/longest)
    yield tuple(max(1,int(n*scale+0.5)) for n in (sw,sh))
    step=1
    while longest>step*1024:step*=2
    if step>1 and longest>=994*step and not sw%step and not sh%step:
        yield sw//step,sh//step


def read_reference(bridge,saved,*,dimension=False,arrangement=False,exclude_group_id=0,recent=None):
    """Read a composite from the same UXP revision (optionally hiding an edited dimension group)."""
    import re
    target=saved['target']
    history=saved.get('canvas_history')
    if type(history) is not int:raise CanvasUnavailable('请重新读取文字后查看原画布',state='limited')
    canvas_key='dimension_canvas' if dimension else 'arrangement_canvas' if arrangement else 'text_canvas'
    document=saved['document'] if (dimension or arrangement) else saved.get('canvas_document')
    canvas_arg={'revision':saved['revision'],'history':history}
    if dimension and type(exclude_group_id) is int and exclude_group_id>0:
        canvas_arg['exclude_group_id']=exclude_group_id
    elif document and recent and recent.target==target and recent.history==history and recent.document==document:
        canvas_arg['reuse_frame_id']=recent.identity
    response=bridge.transport.call('inspect',target=target,**{canvas_key:canvas_arg})
    identity=response['id']
    frame=response.get('result',{})
    if response.get('session')!=target['session'] or frame.get('stale'):raise CanvasTargetChanged()
    if frame.get('unavailable'):raise CanvasUnavailable('当前宿主仅支持文字编辑和拆分',state='limited')
    if (not re.fullmatch('[0-9a-f]{32}',identity) or frame.get('frame_id')!=identity or
            frame.get('document_id')!=target['document_id'] or frame.get('layer_id')!=target['active_layer_id'] or
            type(frame.get('history')) is not int or frame['history']!=history):raise CanvasTargetChanged()
    w,h=frame.get('width'),frame.get('height')
    sw,sh=frame.get('source_width'),frame.get('source_height')
    if any(type(n) is not int or n<1 for n in (w,h,sw,sh)):raise CanvasUnavailable('原画布尺寸无效')
    folder=Path(bridge.transport.folder)
    thumbnail=False
    if document is not None:
        if not isinstance(document,list) or len(document)!=3 or tuple(document[:2])!=(sw,sh):raise CanvasTargetChanged()
        thumbnail=(w,h) in _reference_sizes(sw,sh)
        metrics=frame.get('canvas_metrics')
        if isinstance(metrics,dict):
            fields=('prepare_ms','duplicate_ms','resize_ms','encode_ms','sample_ms','data_ms','output_ms','components','level','beta')
            logging.info('%s image id=%s metrics=%s','Dimension' if dimension else 'Text',identity,
                         {k:metrics[k] for k in fields if type(metrics.get(k)) is int})
        if 'reuse_frame_id' in frame:
            if (not recent or not thumbnail or 'reuse_frame_id' not in canvas_arg or
                    frame['reuse_frame_id']!=canvas_arg['reuse_frame_id'] or identity==recent.identity):
                raise CanvasTargetChanged()
            info=recent.info
            if ((info['width'],info['height'])!=(w,h) or info['mapping']!=recent.identity or
                    frame.get('encoding') not in ('png','rgb','rgba') or
                    (info.get('encoding')=='png')!=(frame.get('encoding')=='png')):
                raise CanvasTargetChanged()
            logging.info('Canvas image id=%s reused validated thumbnail',identity)
            return _mapping(identity,recent.pixels),{**info,'mapping':identity}
    if frame.get('encoding')=='png' and ((w,h)==(sw,sh) or thumbnail):
        memory,info=staged_frame(folder,response,target,check_png_size=document is not None)
    elif max(w,h)<=1024 and (frame.get('encoding')=='rgba' or (thumbnail and frame.get('encoding')=='rgb')):
        rgb=frame['encoding']=='rgb'
        size=w*h*(3 if rgb else 4)
        path=folder/('text-canvas-'+identity+('.rgb' if rgb else '.rgba'))
        try:
            if path.stat().st_size!=size:raise CanvasUnavailable('原画布像素不完整')
            pixels=path.read_bytes()
            if len(pixels)!=size:raise CanvasUnavailable('原画布像素不完整')
            if rgb:
                # Expand opaque thumbnails off the Photoshop thread.
                rgba=bytearray(b'\xff')*(w*h*4)
                for channel in range(3):rgba[channel::4]=pixels[channel::3]
                pixels=rgba
            memory=_mapping(identity,pixels)
        finally:path.unlink(missing_ok=True)
        info={'mapping':identity,'width':w,'height':h,'history':history}
    else:raise CanvasUnavailable('原画布图像格式无效')
    if not exclude_group_id and thumbnail and frame.get('reusable') is True and len(memory)<=6*1024*1024:
        info['_reusable']=True
    return memory,{**info,'source_width':sw,'source_height':sh,'reference':True}


def valid_box(box):
    return (isinstance(box,list) and len(box)==4 and all(type(i) in (int,float) and -64<i<64 for i in box)
            and box[0]<box[2] and box[1]<box[3])


def valid_text_frame(frame):
    return (isinstance(frame,dict) and valid_box(frame.get('box')) and type(frame.get('wrap')) is bool
            and type(frame.get('em')) in (int,float) and 0<frame['em']<8
            and isinstance(frame.get('color'),list) and len(frame['color'])==3
            and all(type(channel) is int and 0<=channel<=255 for channel in frame['color']))


def staged_frame(folder,response,target,*,scale=1,isolated=False,check_png_size=False):
    import re
    identity=response['id']
    frame=response['result']
    if (not re.fullmatch('[0-9a-f]{32}',identity) or frame.get('frame_id')!=identity
            or response['session']!=target['session'] or frame.get('document_id')!=target['document_id']
            or frame.get('layer_id')!=target['active_layer_id'] or frame.get('restored') is not True
            or frame.get('scale',1)!=scale or frame.get('isolated',False) is not isolated):
        raise RuntimeError('草稿图像身份或恢复状态不符')
    path=folder/('text-proof-'+identity+'.png')
    try:
        width,height=frame['width'],frame['height']
        size=path.stat().st_size
        if (type(width) is not int or type(height) is not int or not 0<width<=8192 or not 0<height<=8192
                or width*height>16777216 or not 8<=size<=80*1024*1024):
            raise RuntimeError('草稿图像超出读取范围')
        with path.open('rb') as file:
            if file.read(8)!=b'\x89PNG\r\n\x1a\n':raise RuntimeError('草稿像素格式不符')
            if check_png_size and file.read(16)!=(
                    b'\x00\x00\x00\rIHDR'+width.to_bytes(4,'big')+height.to_bytes(4,'big')):
                raise RuntimeError('参考图实际尺寸与回执不符')
            file.seek(0)
            memory=mmap.mmap(-1,size,tagname='Local\\151500px-menu-canvas-'+identity)
            try:
                import shutil
                shutil.copyfileobj(file,memory)
                if memory.tell()!=size:raise RuntimeError('草稿像素读取不完整')
            except BaseException:memory.close();raise
        return memory,{'mapping':identity,'encoding':'png','bytes':size,'width':width,'height':height,'history':frame['history'],'scale':scale,
                       **({'isolated':True} if isolated else {})}
    finally:path.unlink(missing_ok=True)
