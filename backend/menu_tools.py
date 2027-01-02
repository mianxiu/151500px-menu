"""Caps-owned views of the existing search and single-history text tools."""
import asyncio
import json
import logging
import math
from pathlib import Path
import time
from .capabilities import UxpCapabilities
from .gradient_editor import checked_view
from .operation_target import validate_target
from .layer_context import fresh, validate
from .layer_search import LayerSearch, require_available
from .settings import atomic_json
from .text_tools import TextTools
from .dimension_tools import DimensionTools
from .arrangement import Arrangement
from . import text_canvas,typeset_settings


def document_view_from_gradient(view):
    checked=checked_view(view)
    matrix=checked['matrix']
    det=abs(matrix[0]*matrix[3]-matrix[1]*matrix[2])
    if not math.isfinite(det) or det<1e-8:
        raise ValueError('Photoshop 画布变换不可用')
    matrix_scale=1.0/math.sqrt(det)
    if not math.isfinite(matrix_scale) or not 0.001<=matrix_scale<=64.0:
        raise ValueError('Photoshop 画布倍率超出范围')
    return {'matrix_scale':matrix_scale,'viewport':checked['viewport'],'document':checked['document']}


class MenuTools:
    def __init__(self, app):
        self.app=app
        self.epoch=None
        self.table_target=None
        self.new_text_defaults={}
        self.pending=False
        self.last_request=0
        self.thumbnail_read=None
        self.preview_request=None
        self.search=LayerSearch(app)
        self.text=TextTools(app)
        self.dimension=DimensionTools(app)
        self._canvas_frame=None
        self.dimension_only=False
        self._font_catalog_cache=None
        self._disk_font_catalog=None
        self._font_refresh_session=None
        self._font_disk_lock=asyncio.Lock()

    def _font_catalog_path(self):
        runtime=getattr(self.app,'runtime',None)
        return runtime/'font-catalog-cache.json' if isinstance(runtime,Path) else None

    @staticmethod
    def _valid_font_rows(rows):
        if not isinstance(rows,list) or not rows or len(rows)>4096:return None
        valid=[]
        for row in rows:
            if not isinstance(row,list) or len(row) not in (2,3) or not all(isinstance(v,str) for v in row):
                return None
            if not row[-1] or len(row[-1])>200:return None
            valid.append(row)
        return valid

    def _load_disk_font_catalog(self):
        if self._disk_font_catalog is not None:return self._disk_font_catalog
        path=self._font_catalog_path()
        if not path or not path.exists():return None
        try:
            data=json.loads(path.read_text('utf-8'))
            rows=self._valid_font_rows(data.get('fonts') if isinstance(data,dict) else None)
            if rows:
                self._disk_font_catalog=rows
                return rows
        except (OSError,ValueError):pass
        return None

    def _save_disk_font_catalog(self,rows):
        valid=self._valid_font_rows(rows)
        if not valid:return
        self._disk_font_catalog=valid
        path=self._font_catalog_path()
        if not path:return
        try:atomic_json(path,{'fonts':valid})
        except OSError:pass

    async def _cache_fonts(self,session_id,rows):
        if not session_id or not self._valid_font_rows(rows):return
        self._font_catalog_cache=(session_id,rows)
        async with self._font_disk_lock:
            await asyncio.to_thread(self._save_disk_font_catalog,rows)

    def _schedule_font_catalog_refresh(self,session_id):
        if not session_id or self._font_refresh_session==session_id:return
        bridge=getattr(self.app,'bridge',None)
        transport=getattr(bridge,'transport',None)
        if not transport or not callable(getattr(transport,'call',None)):return
        self._font_refresh_session=session_id
        async def refresh():
            try:
                for delay in (1.5,2,3,5,8):
                    await asyncio.sleep(delay)
                    if self._font_refresh_session!=session_id:return
                    if self._font_catalog_cache and self._font_catalog_cache[0]==session_id:return
                    if not self.pending and self.preview_request is None:
                        try:require_available(self.app)
                        except RuntimeError:continue
                        break
                else:return
                catalog=await asyncio.to_thread(transport.call,'inspect',text_fonts=True)
                if (self._font_refresh_session==session_id and isinstance(catalog,dict)
                        and catalog.get('session')==session_id and not self.pending):
                    await self._cache_fonts(session_id,catalog.get('fonts'))
            except Exception as error:
                logging.debug('Background font catalog refresh skipped: %s',error)
            finally:
                if self._font_refresh_session==session_id:self._font_refresh_session=None
        try:return asyncio.get_running_loop().create_task(refresh())
        except RuntimeError:self._font_refresh_session=None

    async def _read_document_view(self,target):
        bridge=getattr(self.app,'bridge',None)
        transport=getattr(bridge,'transport',None)
        if not transport or not isinstance(target,dict):
            return None
        ids=target.get('layer_ids')
        session=target.get('session')
        if (not isinstance(session,str) or not session or
                not isinstance(ids,list) or len(ids)!=1 or
                type(target.get('document_id')) is not int or
                type(target.get('active_layer_id')) is not int):
            return None
        try:
            observe=getattr(transport,'observe',None)
            if not callable(observe):
                return None
            observed=await asyncio.to_thread(observe)
            if not isinstance(observed,tuple) or len(observed)!=2 or not isinstance(observed[1],dict):
                return None
            heartbeat=observed[1]
            if heartbeat.get('session')!=session or not UxpCapabilities.from_heartbeat(heartbeat).gradient_view:
                return None
            response=await asyncio.to_thread(transport.call,'inspect',gradient_view_target=target)
            if not isinstance(response,dict) or response.get('session')!=session:
                return None
            return document_view_from_gradient(response.get('gradient_view'))
        except Exception as error:
            logging.debug('Typeset document view read skipped: %s',error)
            return None

    async def split_selection(self,desktop,epoch,original,first):
        # UXP publishes selection independently of the completed history step.
        # Wait only while the monitor still sees the source or has no sample.
        deadline=time.monotonic()+1.5
        while desktop.visible and desktop.menu_epoch==epoch:
            current=desktop.layer_context
            if current.get('session') and current['session']!=original.get('session'):break
            if current.get('document_id') and current['document_id']!=original.get('document_id'):break
            if fresh(current):
                if current.get('layer_ids')==[first]:return current
                if current.get('layer_ids') and current['layer_ids']!=original.get('layer_ids'):break
            if time.monotonic()>=deadline:break
            await asyncio.sleep(.04)
        return {}

    async def open(self,args):
        params=args.get('params',{})
        if not isinstance(params,dict) or set(params)-{'mode'}:raise ValueError('无效的工具参数')
        epoch=args.get('menu_epoch')
        if epoch is not None and (type(epoch) is not int or epoch<=0):raise ValueError('无效的菜单会话')
        mode=params.get('mode','search')
        if mode not in ('search','split','typeset','table','new-text','dimension','arrange'):raise ValueError('未知的Caps工具')
        require_available(self.app)
        if self.pending or self.app.panel_lock.locked():raise RuntimeError('工具正在处理，本次未接受')
        return await self._open(mode,epoch,input_guard=args.get('input_guard'))

    async def _open(self,mode,epoch,*,input_guard=None,selected_text=None,thumbnail_read=None):
        started=time.monotonic()
        async with self.app.panel_lock:
            options={}
            if input_guard is not None:options['input_guard']=input_guard
            if selected_text is not None:options['selected_text']=selected_text
            epoch=await asyncio.to_thread(self.app.desktop.open_menu_tools,mode,epoch,**options)
            try:
                require_available(self.app)
                self.table_target=None
                if mode in ('table','new-text'):
                    # Creating a new smart object uses the current insertion layer.
                    # Canvas Caps can still display the last layer seen by its background poll.
                    captured=(await asyncio.to_thread(self.app.bridge.transport.call,'capture'))['target']
                    target=validate_target(captured)
                    if len(target['layer_ids'])!=1 or not captured.get('session'):
                        raise RuntimeError('请单选一个表格放置图层')
                    await asyncio.to_thread(self.app.desktop.require_menu_tools,epoch)
                    self.table_target={**target,'session':captured['session']}
            except Exception:
                await asyncio.to_thread(self.app.desktop.hide_if_epoch,epoch)
                raise
            self.epoch=epoch
            self.table_only=mode=='table'
            self.dimension_only=mode=='dimension'
            self.arrangement=Arrangement(self.app) if mode=='arrange' else None
            self.new_text=mode=='new-text'
            self.last_request=0
            self.search=LayerSearch(self.app)
            self.text=thumbnail_read[0] if thumbnail_read else TextTools(self.app)
            self.dimension=DimensionTools(self.app)
            self.thumbnail_read=thumbnail_read[1] if thumbnail_read else None
            event={'type':'menu.tools.opened','epoch':epoch,'mode':mode}
            if mode in ('typeset','table','new-text','dimension') or (mode=='arrange' and getattr(self.app,'runtime',None)):
                event['view_settings']=typeset_settings.load(self.app.runtime/'typeset-view.json')
                self.new_text_defaults=event['view_settings'].get('new_text_style',{})
                if mode!='arrange':
                    event['style_library']=typeset_settings.load_styles(self.app.runtime/'typeset-styles.json')
                    event['table_presets']=typeset_settings.load_table_presets(self.app.runtime/'table-presets.json')
                logging.info('Typeset epoch=%s stage=open elapsed_ms=%d',epoch,(time.monotonic()-started)*1000)
            self.app.desktop.event(event)
        return {'message':'Caps工具已打开','epoch':epoch}

    async def open_text_thumbnail(self,event):
        require_available(self.app)
        desktop=self.app.desktop
        context=await asyncio.to_thread(desktop.require_text_thumbnail,event)
        if context is None or self.pending or self.app.panel_lock.locked():return
        self.pending=True
        try:
            # This read recalculates the real Photoshop target and validates the
            # XMP. The native pixels alone never authorize opening or writing.
            reader=TextTools(self.app)
            verified=await reader.read({},fast=True)
            current=await asyncio.to_thread(desktop.require_text_thumbnail,event,accepted=context)
            keys=('session','document_id','layer_ids')
            if current is None or not verified.get('vector_object') or any(
                    verified['target'].get(key)!=context.get(key) or current.get(key)!=context.get(key) for key in keys):return
            return await self._open('typeset',None,selected_text=current,thumbnail_read=(reader,verified))
        finally:
            self.pending=False

    async def preferences(self,args):
        epoch=args.get('menu_epoch');value=args.get('params')
        style_actions=({'style_name','style'},{'style_name','style_op'},{'style_name','style_op','new_name'})
        if (type(epoch) is not int or epoch!=self.epoch or
                not isinstance(value,dict) or set(value) not in ({'view_settings'},{'table_preset'},{'dimension_draft'},*style_actions)):
            raise ValueError('排版设置会话已改变')
        desktop=self.app.desktop
        if not desktop.visible or not desktop.typeset_open or desktop.menu_epoch!=epoch:
            raise ValueError('排版设置会话已关闭')
        if 'view_settings' in value:
            saved=typeset_settings.save(self.app.runtime/'typeset-view.json',value['view_settings'])
            return {'view_settings':saved}
        if 'dimension_draft' in value:
            event={'type':'menu.tools.styles','epoch':epoch,'domain':'dimension_draft'}
            try:
                res=await asyncio.to_thread(self.dimension.handle_draft,value['dimension_draft'])
            except (ValueError,OSError) as error:
                desktop.event({**event,'ok':False,'message':str(error)})
                raise ValueError(str(error)) from error
            desktop.event({**event,'ok':True,**res})
            return res
        if 'table_preset' in value:
            event={'type':'menu.tools.styles','epoch':epoch,'domain':'table'}
            try:
                presets,selected=typeset_settings.edit_table_presets(self.app.runtime/'table-presets.json',value['table_preset'])
            except ValueError as error:
                desktop.event({**event,'ok':False,'message':str(error)})
                raise
            except OSError as error:
                message='无法保存表格预设'
                desktop.event({**event,'ok':False,'message':message})
                raise ValueError(message) from error
            desktop.event({**event,'ok':True,'table_presets':presets,'selected':selected})
            return {'table_presets':presets,'selected':selected}
        styles_file=self.app.runtime/'typeset-styles.json'
        try:
            if 'style' in value:
                styles=typeset_settings.save_style(styles_file,value['style_name'],value['style'])
                selected=typeset_settings.style_name(value['style_name'])
            elif value['style_op']=='rename' and 'new_name' in value:
                selected=typeset_settings.style_name(value['new_name'])
                styles=typeset_settings.edit_style(styles_file,value['style_name'],rename_to=selected)
            elif value['style_op']=='delete' and 'new_name' not in value:
                styles=typeset_settings.edit_style(styles_file,value['style_name'])
                selected=''
            else:
                raise ValueError('无效的样式预设操作')
        except ValueError as error:
            desktop.event({'type':'menu.tools.styles','epoch':epoch,'ok':False,'message':str(error)})
            raise
        desktop.event({'type':'menu.tools.styles','epoch':epoch,'ok':True,'styles':styles,'selected_style':selected})
        return {'styles':styles}

    async def request(self,args):
        epoch=args.get('menu_epoch');value=args.get('params',{})
        if (type(epoch) is not int or epoch<=0 or not isinstance(value,dict) or set(value)!={'request','action','args'} or
                type(value['request']) is not int or not 1<=value['request']<=2147483647 or
                value['action'] not in ('layers.search','layers.focus','layers.edit-text','text.read','text.fonts','text.canvas','text.split','text.find','text.preview','text.proof','text.apply','text.write','text.multi.apply','text.vector','text.table','text.table.layout','dimension.read','dimension.apply','dimension.preset.save','dimension.preset.delete','arrange.read','arrange.plan','arrange.apply') or not isinstance(value['args'],dict)):
            raise ValueError('无效的Caps工具请求')
        async def guard(_target=None):
            if epoch != self.epoch:raise RuntimeError('工具会话已改变，本次未执行')
            await asyncio.to_thread(self.app.desktop.require_menu_tools,epoch)
        event={'type':'menu.tools.result','epoch':epoch,'request':value['request'],'action':value['action']}
        if self.pending and epoch==self.epoch and value['request']==self.last_request:return {'message':'已忽略重复工具请求'}
        if self.pending or self.preview_request is not None:
            self.app.desktop.event({**event,'ok':False,'error':'操作进行中，本次请求未接受'})
            return {'message':'操作进行中'}
        self.pending=True
        action,params=value['action'],value['args']
        read_trace=action in ('text.read','text.canvas','dimension.read')
        started=time.monotonic()
        stage='guard'
        try:
            await guard();require_available(self.app)
            if value['request']<=self.last_request:raise RuntimeError('已忽略重复工具请求')
            self.last_request=value['request']
            initial=self.thumbnail_read
            self.thumbnail_read=None
            if action in ('text.vector','text.table','text.apply','text.write','text.multi.apply','text.split'):
                loop=asyncio.get_running_loop()
                def progress(message):
                    loop.call_soon_threadsafe(self.app.desktop.event,{**event,'type':'menu.tools.progress','message':message})
                self.text.progress=progress
                progress('正在核对文档和图层')
            stage='read'
            if getattr(self,'table_only',False) and action not in ('text.read','text.canvas','text.table','text.table.layout'):raise ValueError('独立表格不支持此操作')
            if getattr(self,'dimension_only',False) and action not in ('dimension.read','dimension.apply','dimension.preset.save','dimension.preset.delete','text.canvas','text.fonts'):raise ValueError('尺寸标注不支持此操作')
            if getattr(self,'arrangement',None) is not None and action not in ('arrange.read','arrange.plan','arrange.apply','text.canvas'):
                raise ValueError('工具会话与阵列操作不匹配')
            if getattr(self,'arrangement',None) is None and action.startswith('arrange.'):
                raise ValueError('工具会话与阵列操作不匹配')
            if action.startswith('arrange.'):
                result=await self.arrangement.dispatch(action,params,guard)
                if action=='arrange.read':
                    await guard()
                    if getattr(self.app,'runtime',None):
                        canvas=text_canvas.connection(self.app.runtime,self.app.desktop.target)
                        result['canvas_available']=bool(canvas or result.get('canvas_reference_available'))
                    else:
                        result['canvas_available']=bool(result.get('canvas_reference_available'))
            elif action=='dimension.read':
                result=await self.dimension.read(params)
                await guard()
                if getattr(self.app,'runtime',None):
                    canvas=text_canvas.connection(self.app.runtime,self.app.desktop.target)
                    result['canvas_available']=bool(canvas or result.get('canvas_reference_available'))
                else:
                    result['canvas_available']=bool(result.get('canvas_reference_available'))
                # DimensionPanel opens fitted to its own viewport. Waiting for
                # a second gradient-view inspection used to block its first frame.
            elif action=='dimension.apply':
                result=await self.dimension.apply(params,menu_guard=guard)
            elif action=='dimension.preset.save':
                result=await asyncio.to_thread(self.dimension.save_preset,params)
                await guard()
            elif action=='dimension.preset.delete':
                result=await asyncio.to_thread(self.dimension.delete_preset,params)
                await guard()
            elif action=='layers.search':
                result=await self.search.search(params)
                await guard()
                await asyncio.to_thread(self.app.desktop.resize_menu_tools,epoch,len(result['items']))
            elif action=='layers.focus':result=await self.search.focus(params,menu_guard=guard)
            elif action=='layers.edit-text':
                search,row=self.search.destination(params)
                if row.get('type')!='text' and not (row.get('type')=='smart-object' and row.get('text_source') is True):
                    raise ValueError('请双击可编辑文字或文字源的缩略图')
                await self.search.focus(params,menu_guard=guard)
                await guard()
                desktop=self.app.desktop
                target={'session':search['session'],'document_id':row['document_id'],'layer_ids':[row['layer_id']]}
                def matches(context):
                    return (fresh(context) and context.get('locked') is False and
                            all(context.get(key)==value for key,value in target.items()))

                context=dict(desktop.layer_context)
                if not matches(context):
                    # The selection transaction can return before its deferred context.
                    response=await asyncio.to_thread(self.app.bridge.transport.call,'inspect',
                        expected_session=target['session'],layer_selection=True)
                    await guard()
                    context=validate(response.get('layer_context'),target['session'])
                    if not matches(context):
                        raise ValueError('文字选择已改变或仍锁定')
                    desktop.layer_context=dict(context)
                if row['type']=='smart-object':
                    verified=await self.text.read({},fast=True)
                    if not verified.get('vector_object') or any(verified['target'].get(key)!=context.get(key) for key in ('session','document_id','layer_ids')):
                        raise ValueError('无法核对所选对象的文字源')
                    context['text_source']=True
                return await self._open('typeset',epoch,selected_text=context)
            elif action=='text.read':
                new_text=getattr(self,'new_text',False)
                context=self.app.desktop.layer_context if initial else {}
                if initial and not params and fresh(context) and all(context.get(k)==initial['target'].get(k) for k in ('session','document_id','layer_ids')):
                    result=initial
                else:
                    options={}
                    if new_text:options={'new_text':True,'new_text_style':self.new_text_defaults}
                    elif getattr(self,'table_only',False):options['table_only']=True
                    result=await self.text.read(params,fast=True,trace=(epoch,value['request']),**options)
                stage='target'
                await guard()
                target=self.table_target if new_text or getattr(self,'table_only',False) else self.app.desktop.menu_layer_context or {}
                if any(target.get(key)!=result['target'].get(key) for key in ('session','document_id','layer_ids')):
                    self.text.snapshot=None
                    raise RuntimeError('文字目标已改变，请重新打开菜单')
                if getattr(self.app,'runtime',None):
                    canvas=text_canvas.connection(self.app.runtime,self.app.desktop.target)
                    result['canvas_available']=bool(canvas or result.get('canvas_reference_available'))
                    result['canvas_edit_available']=bool(canvas and canvas['version']>=2 and 'table' not in result)
                document_view=await self._read_document_view(result['target'])
                if document_view is not None:
                    await guard()
                    result['document_view']=document_view
                session_id=result['target'].get('session')
                if self._font_refresh_session!=session_id:self._font_refresh_session=None
                if isinstance(result.get('fonts'),list) and result['fonts']:
                    await self._cache_fonts(session_id,result['fonts'])
                    await guard()
                elif result.get('fonts_available') is True:
                    if self._font_catalog_cache and self._font_catalog_cache[0]==session_id:
                        result['fonts']=self._font_catalog_cache[1]
                    else:
                        async with self._font_disk_lock:
                            disk_fonts=await asyncio.to_thread(self._load_disk_font_catalog)
                        await guard()
                        if disk_fonts:
                            result['fonts']=disk_fonts
                            self._schedule_font_catalog_refresh(session_id)
            elif action=='text.fonts':
                dim_mode=getattr(self,'dimension_only',False)
                saved=self.dimension.snapshot if dim_mode else self.text.snapshot
                if (not saved or set(params)!={'revision'} or params['revision']!=saved['revision']
                        or (not dim_mode and saved.get('fonts_available') is not True)):
                    raise ValueError('请重新读取标注后选择字体' if dim_mode else '请重新读取文字后选择字体')
                session_id=saved['target']['session']
                if self._font_catalog_cache and self._font_catalog_cache[0]==session_id:
                    await guard()
                    result={'fonts':self._font_catalog_cache[1]}
                else:
                    catalog=await asyncio.to_thread(self.app.bridge.transport.call,'inspect',text_fonts=True)
                    if catalog.get('session')!=session_id or not isinstance(catalog.get('fonts'),list):
                        raise RuntimeError('PS 字体目录已过期，请重新读取')
                    if catalog['fonts']:
                        await self._cache_fonts(session_id,catalog['fonts'])
                    await guard()
                    result={'fonts':catalog['fonts']}
            elif action=='text.canvas':
                dim_mode=getattr(self,'dimension_only',False)
                arr_mode=getattr(self,'arrangement',None) is not None
                saved=self.dimension.snapshot if dim_mode else self.arrangement.snapshot if arr_mode else self.text.snapshot
                background=params.get('background',False)
                exclude_group_id=params.get('exclude_group_id',0) if dim_mode else 0
                allowed_keys={'revision','background','exclude_group_id'} if dim_mode else {'revision','background'}
                if (not saved or params.get('revision')!=saved['revision'] or set(params)-allowed_keys
                        or type(background) is not bool or type(exclude_group_id) is not int or exclude_group_id<0):
                    raise ValueError('请重新读取当前排版目标')
                if dim_mode and exclude_group_id>0 and exclude_group_id not in saved.get('existing_group_ids',set()):
                    raise ValueError('要隐藏的标注图层组无效')
                reference=saved.get('canvas_reference_available') is True
                if (saved.get('table_only') or saved.get('new_text') or saved.get('multi_text') or dim_mode or arr_mode) and background:
                    raise ValueError('当前模式需要读取原画布')
                canvas_conn=text_canvas.connection(self.app.runtime,self.app.desktop.target) if getattr(self.app,'runtime',None) else None
                canvas_installed=getattr(getattr(self.app,'canvas_install',None),'inspection',{}).get('installation')=='installed'
                options={'recent':self._canvas_frame} if self._canvas_frame and not exclude_group_id else {}
                # When editing an existing dimension group, always use UXP read_reference so the edited group is hidden cleanly.
                if dim_mode and exclude_group_id>0 and reference:
                    memory,result=await asyncio.to_thread(text_canvas.read_reference,self.app.bridge,saved,dimension=True,exclude_group_id=exclude_group_id)
                # On PS 24.2+ where ps.imaging.getPixels is available and Generator is not connected,
                # skip waiting on Generator and read the reference canvas directly.
                elif (background and (canvas_conn or not reference)) or (not background and not reference):
                    try:
                        memory,result=await text_canvas.read(self.app.runtime,self.app.desktop.target,saved['target'],background=background,
                                                             trace=(epoch,value['request']),legacy_bridge=self.app.bridge,installed=canvas_installed)
                    except text_canvas.CanvasUnavailable as error:
                        if type(saved.get('canvas_history')) is int and type(error.history) is int and error.history!=saved['canvas_history']:
                            raise text_canvas.CanvasTargetChanged() from error
                        if error.state!='limited' or not reference:raise
                        await guard()
                        memory,result=await asyncio.to_thread(text_canvas.read_reference,self.app.bridge,saved,dimension=dim_mode,exclude_group_id=exclude_group_id,**({'arrangement':True} if arr_mode else {}),**options)
                else:
                    try:
                        memory,result=await asyncio.to_thread(text_canvas.read_reference,self.app.bridge,saved,
                                                             dimension=dim_mode,exclude_group_id=exclude_group_id,**({'arrangement':True} if arr_mode else {}),**options)
                    except text_canvas.CanvasUnavailable as error:
                        if isinstance(error,text_canvas.CanvasTargetChanged) or not canvas_conn:raise
                        await guard()
                        memory,result=await text_canvas.read(self.app.runtime,self.app.desktop.target,saved['target'],background=background,
                                                             trace=(epoch,value['request']),legacy_bridge=self.app.bridge,installed=canvas_installed)
                try:
                    stage='target'
                    await guard()
                    if type(saved.get('canvas_history')) is int:
                        if result.get('history')!=saved['canvas_history']:raise text_canvas.CanvasTargetChanged()
                    else:
                        # Older executors create a new revision for each inspect.
                        # It can replace this revision only after matching the source.
                        latest=(await asyncio.to_thread(self.app.bridge.transport.call,'inspect',text_inspect=True,text_fast=True))['text']
                        keys=('target','name','object_xmp','proof_size','proof_resolution') if saved.get('vector_object') else ('target','name','text','style_source','resolution','proof_size')
                        if 'table' in saved:keys+=('object_frame','object_canvas_size')
                        if any(latest.get(k)!=saved.get(k) for k in keys):raise text_canvas.CanvasTargetChanged()
                        await guard()
                        if latest['revision']!=saved['revision']:
                            saved['revision']=latest['revision']
                            self.text.plan=self.text.transient_plan=self.text.proved=None
                        if type(latest.get('canvas_history')) is int:
                            if result.get('history')!=latest['canvas_history']:raise text_canvas.CanvasTargetChanged()
                            saved['canvas_history']=latest['canvas_history']
                    if not background:result['reference']=True
                    result['revision']=saved['revision']
                    if result.pop('_reusable',False) and result.get('reference') and not exclude_group_id:
                        # Keep one private copy for at most the lifetime of the
                        # original mapping. A hit never extends that lifetime.
                        key=result['mapping']
                        document=saved['document'] if (dim_mode or arr_mode) else saved['canvas_document']
                        self._canvas_frame=text_canvas.CanvasFrame(key,saved['target'],saved['canvas_history'],
                                                                  document,dict(result),memory[:])
                        def expire():
                            if self._canvas_frame and self._canvas_frame.identity==key:self._canvas_frame=None
                        asyncio.get_running_loop().call_later(20,expire)
                except BaseException:memory.close();raise
                asyncio.get_running_loop().call_later(20,memory.close)
            elif action=='text.find':
                result=await self.text.find(params)
                await guard()
            elif action=='text.preview':
                result=await self.text.preview(params)
                await guard()
            elif action=='text.proof':
                memory,result=await self.text.proof(params,menu_guard=guard)
                try:await guard()
                except BaseException:memory.close();raise
                asyncio.get_running_loop().call_later(20,memory.close)
            elif action=='text.apply':result=await self.text.apply(params,menu_guard=guard)
            elif action=='text.write':result=await self.text.write(params,menu_guard=guard)
            elif action=='text.multi.apply':result=await self.text.multi_apply(params,menu_guard=guard)
            elif action=='text.table.layout':
                result=await self.text.table_layout(params)
                await guard()
            elif action=='text.table':result=await self.text.table(params,menu_guard=guard)
            elif action=='text.vector':result=await self.text.vector(params,menu_guard=guard)
            else:result=await self.text.split(params,menu_guard=guard)
            if action in ('text.apply','text.split','text.write','text.multi.apply','text.table','text.vector') and result.get('result'):
                desktop=self.app.desktop
                original=self.table_target if getattr(self,'new_text',False) else desktop.menu_layer_context or {}
                current=desktop.layer_context
                written=json.loads(result['result'])
                new_text_engine=(action,written.get('engine')) in (('text.vector','native-pdf-vector'),('text.apply','native-text-layer'))
                if (getattr(self,'new_text',False) and new_text_engine and written.get('verified') is True and
                        'new_text_style' in written):
                    try:
                        path=self.app.runtime/'typeset-view.json'
                        style=typeset_settings.new_text_style(written['new_text_style'])
                        typeset_settings.save(path,{**typeset_settings.load(path),'new_text_style':style})
                        self.new_text_defaults=style
                    except (OSError,ValueError) as error:
                        logging.warning('New text settings could not be saved: %s',error)
                next_layer=None
                created=written.get('layer_ids')
                if created is not None or action=='text.split':
                    # Splitting finishes in Photoshop and closes the standalone editor
                    # instead of reopening on the first split layer.
                    next_layer=None
                elif action=='text.table' or (getattr(self,'new_text',False) and new_text_engine):
                    next_layer=written.get('layer_id')
                if type(next_layer) is int and next_layer>0:
                    result['continue_editing']=bool(epoch==desktop.menu_epoch and desktop.visible and fresh(current)
                        and written.get('verified') and current.get('layer_ids')==[next_layer]
                        and all(original.get(k)==current.get(k) for k in ('session','document_id')))
                    if result['continue_editing']:
                        desktop.menu_layer_context=dict(current)
                        self.new_text=False
            self.app.desktop.event({**event,'ok':True,'result':result})
            if read_trace:
                logging.info('Typeset epoch=%s request=%s action=%s stage=sent elapsed_ms=%d',
                             epoch,value['request'],action,(time.monotonic()-started)*1000)
            if action in ('text.split','text.apply','text.write','text.multi.apply','text.vector','text.table','layers.focus','dimension.apply','arrange.apply'):
                await self.app.broadcast({'type':'notice','scope':'operation','ok':True,'message':result['message']})
            return result
        except Exception as error:
            if isinstance(error,text_canvas.CanvasTargetChanged):
                self.text.snapshot=self.text.plan=self.text.transient_plan=self.text.proved=None
                self.dimension.snapshot=None
            state=({'canvas_state':error.state} if isinstance(error,text_canvas.CanvasUnavailable) else {})
            self.app.desktop.event({**event,'ok':False,'error':str(error),**state})
            if read_trace:
                logging.info('Typeset epoch=%s request=%s action=%s stage=%s elapsed_ms=%d outcome=%s',
                             epoch,value['request'],action,stage,(time.monotonic()-started)*1000,state.get('canvas_state',type(error).__name__))
            if value['action'] in ('text.split','text.apply','text.write','text.multi.apply','text.vector','text.table','layers.focus','dimension.apply','arrange.apply'):
                await self.app.broadcast({'type':'notice','scope':'operation','ok':False,'message':str(error)})
            return {'message':str(error),'error':str(error)}
        finally:self.pending=False

    async def preview(self,args):
        epoch=args.get('menu_epoch');params=args.get('params',{})
        if (type(epoch) is not int or epoch<=0 or not isinstance(params,dict) or set(params)!={'request','search_id','index'} or
                type(params['request']) is not int or not 1<=params['request']<=2147483647):raise ValueError('无效的图层预览请求')
        event={'type':'menu.tools.preview.result','epoch':epoch,'request':params['request']}
        identity=(epoch,params['request'])
        if self.preview_request==identity:return {'error':'已忽略重复预览请求'}
        acquired=False
        try:
            if self.preview_request is not None or self.pending:raise RuntimeError('查找或预览读取中，本次未接受')
            if epoch!=self.epoch:raise RuntimeError('查找已关闭或重新打开')
            await asyncio.to_thread(self.app.desktop.require_menu_tools,epoch)
            require_available(self.app);self.preview_request=identity;acquired=True
            async def guard(_target=None):
                if epoch!=self.epoch:raise RuntimeError('查找已关闭或重新打开')
                await asyncio.to_thread(self.app.desktop.require_menu_tools,epoch)
            result=await self.search.preview(params,menu_guard=guard)
            if epoch!=self.epoch:return {'message':'已忽略旧预览'}
            await asyncio.to_thread(self.app.desktop.require_menu_tools,epoch)
            self.app.desktop.event({**event,'ok':True,'result':result})
            return {'message':'预览已读取'}
        except Exception as error:
            self.app.desktop.event({**event,'ok':False,'error':str(error)})
            return {'error':str(error)}
        finally:
            if acquired and self.preview_request==identity:self.preview_request=None
