"""Plan layer placements outside Photoshop. All coordinates are document pixels."""
import asyncio
import bisect
import colorsys
import copy
import math
import random
from .operation_target import validate_target

MAX_COPIES = 128
LIMIT = 300000


def number(value, low, high, *, integer=False):
    if (type(value) not in (float,int) or integer and type(value) is not int or
            not low <= value <= high):
        raise ValueError('阵列参数不是有效范围内的数值')
    return value


def point(value):
    if not isinstance(value,(list,tuple)) or len(value)!=2:
        raise ValueError('路径坐标需要 X 和 Y')
    return tuple(number(x,-LIMIT,LIMIT) for x in value)


class Spine:
    def __init__(self, points):
        if not isinstance(points,list) or not 2 <= len(points) <= 64:
            raise ValueError('路径需要 2 至 64 个点')
        self.points = [point(points[0])]
        self.distance = [0.]
        for value in points[1:]:
            p = point(value)
            length = math.dist(self.points[-1],p)
            if length:
                self.points.append(p)
                self.distance.append(self.distance[-1]+length)
        self.length = self.distance[-1]
        if not self.length:
            raise ValueError('路径总长度为零')

    def at(self, fraction):
        distance = self.length * number(fraction,0,1)
        i = min(len(self.points)-1,bisect.bisect_right(self.distance,distance))
        t = (distance-self.distance[i-1])/(self.distance[i]-self.distance[i-1])
        return tuple(a+(b-a)*t for a,b in zip(self.points[i-1],self.points[i]))

    def tangent_angle(self, fraction):
        distance = self.length * number(fraction,0,1)
        i = min(len(self.points)-1,max(1,bisect.bisect_right(self.distance,distance)))
        dx = self.points[i][0]-self.points[i-1][0]
        dy = self.points[i][1]-self.points[i-1][1]
        return math.degrees(math.atan2(dy,dx))


def _oklab(rgb):
    def linear(c):
        c /= 255
        return c/12.92 if c<=.04045 else ((c+.055)/1.055)**2.4
    r,g,b = map(linear,rgb)
    l = (.4122214708*r+.5363325363*g+.0514459929*b)**(1/3)
    m = (.2119034982*r+.6806995451*g+.1073969566*b)**(1/3)
    s = (.0883024619*r+.2817188376*g+.6299787005*b)**(1/3)
    return (.2104542553*l+.793617785*m-.0040720468*s,
            1.9779984951*l-2.428592205*m+.4505937099*s,
            .0259040371*l+.7827717662*m-.808675766*s)


def _srgb(lightness,a,b):
    def encode(c):
        c = min(1,max(0,c))
        return 255*(12.92*c if c<=.0031308 else 1.055*c**(1/2.4)-.055)
    l = (lightness+.3963377774*a+.2158037573*b)**3
    m = (lightness-.1055613458*a-.0638541728*b)**3
    s = (lightness-.0894841775*a-1.291485548*b)**3
    return [encode(c) for c in (4.0767416621*l-3.3077115913*m+.2309699292*s,
                                 -1.2684380046*l+2.6097574011*m-.3413193965*s,
                                 -.0041960863*l-.7034186147*m+1.707614701*s)]


def _color(value):
    if value is None:
        return None
    if not isinstance(value,list) or len(value)!=3:
        raise ValueError('请使用纯色 RGB 形状')
    return [number(channel,0,255) for channel in value]


def _mix(a,b,t,perceptual):
    if a is None and b is None:
        return None
    if a is None or b is None:
        raise ValueError('混合两端的填充类型不一致')
    left,right = (_oklab(a),_oklab(b)) if perceptual else (a,b)
    result = [x+(y-x)*t for x,y in zip(left,right)]
    return _srgb(*result) if perceptual else result


def _turn(color,degrees):
    if not degrees:
        return color
    if color is None:
        raise ValueError('色相步进需要纯色 RGB 形状')
    h,s,v = colorsys.rgb_to_hsv(*(c/255 for c in color))
    return [255*c for c in colorsys.hsv_to_rgb((h+degrees/360)%1,s,v)]


def _layer(item):
    if not isinstance(item,dict):
        raise ValueError('无效的选层信息')
    return dict(id=number(item.get('id'),1,2**53-1,integer=True),
                x=number(item.get('x'),-LIMIT,LIMIT),y=number(item.get('y'),-LIMIT,LIMIT),
                width=number(item.get('width'),.01,LIMIT),height=number(item.get('height'),.01,LIMIT),
                opacity=number(item.get('opacity'),0,100),rgb=_color(item.get('rgb')))


def measure_step(layers):
    """Measure two samples without inferring rotation from an axis-aligned box."""
    if len(layers)!=2:
        return None
    a,b=layers
    step=[b['x']-a['x'],b['y']-a['y']]
    sx,sy=(100*b[k]/a[k] for k in ('width','height'))
    if not (1<=sx<=1000 and 1<=sy<=1000) or max(map(abs,step))>LIMIT:
        return None
    hue=0
    if a['rgb'] and b['rgb']:
        left,right=(colorsys.rgb_to_hsv(*row['rgb']) for row in (a,b))
        if min(left[1],right[1])>1e-6:
            hue=((right[0]-left[0])*360+180)%360-180
    return dict(step=step,scale=sx,scale_y=sy,opacity=b['opacity']-a['opacity'],hue=hue)


def _stored_params(params):
    # A compact command must reopen with the same defaults as its preview.
    full = dict(columns=1, step=[0,0], center=[0,0], sweep=360, scale=100,
                rotate=0, opacity=0, hue=0, jitter=0, seed=0, spacing=0, perceptual=True)
    full.update(params)
    if not full.get('path'):
        full.pop('path', None)
    if not full.get('stagger'):
        full.pop('stagger', None)
    if not full.get('orient'):
        full.pop('orient', None)
    if not full.get('gap_mode'):
        full.pop('gap_mode', None)
    full.pop('replace_group', None)
    return full


def plan(layers, params):
    if not isinstance(layers,list) or not 1<=len(layers)<=16 or not isinstance(params,dict):
        raise ValueError('请选择 1 至 16 个有效源图层')
    layers = [_layer(layer) for layer in layers]
    if len({layer['id'] for layer in layers})!=len(layers):
        raise ValueError('源图层重复')
    if params.keys()-{'mode','count','spacing','columns','rows','step','center','sweep','scale','scale_y','rotate',
                      'opacity','hue','jitter','seed','path','perceptual','morph','stagger','orient','gap_mode','replace_group'}:
        raise ValueError('存在不支持的阵列参数')
    mode = params.get('mode')
    if mode=='repeat':
        if len(layers)!=2:
            raise ValueError('续排需要两个样本图层')
        layers=layers[1:]
    elif mode not in ('line','grid','radial','path','blend') or (mode=='blend') != (len(layers)>1):
        raise ValueError('阵列需要一个源图层，混合需要至少两个源图层')
    count = number(params.get('count'),1,MAX_COPIES,integer=True)
    step = point(params.get('step',[0,0]))
    center = point(params.get('center',[0,0]))
    columns = number(params.get('columns',1),1,MAX_COPIES,integer=True)
    if 'rows' in params:
        number(params['rows'],1,MAX_COPIES,integer=True)
    stagger = number(params.get('stagger',0),-2,2)
    orient = params.get('orient',False)
    gap_mode = params.get('gap_mode',False)
    replace_group = params.get('replace_group',False)
    if type(orient) is not bool or type(gap_mode) is not bool or type(replace_group) is not bool:
        raise ValueError('无效的阵列选项')
    sweep = number(params.get('sweep',360),-360,360)
    scale = number(params.get('scale',100),1,1000)/100
    scale_y = number(params.get('scale_y',params.get('scale',100)),1,1000)/100
    rotation = number(params.get('rotate',0),-360,360)
    opacity = number(params.get('opacity',0),-100,100)
    hue = number(params.get('hue',0),-360,360)
    jitter = number(params.get('jitter',0),0,10000)
    rng = random.Random(number(params.get('seed',0),0,2**31-1,integer=True))
    spacing = number(params.get('spacing',0),0,LIMIT)
    perceptual = params.get('perceptual',True)
    morph = params.get('morph',False)
    if type(perceptual) is not bool or type(morph) is not bool or (morph and mode!='blend'):
        raise ValueError('无效的插值选项')
    path = params.get('path',[])
    if not isinstance(path,list) or path and (mode not in ('path','blend') or len(layers)>2):
        raise ValueError('路径脊线适用于单层阵列或双层混合')
    spine = Spine(path) if path or mode=='path' else None
    if spacing and not spine and mode!='blend':
        raise ValueError('间距选项适用于路径和混合')
    result = []
    for index in range(max(1,len(layers)-1)):
        start = layers[index]
        end = layers[index+1] if mode=='blend' else start
        x0,y0 = start['x'],start['y']
        dx,dy = end['x']-x0,end['y']-y0
        if mode=='blend' and spine and (math.dist(spine.points[0],(x0,y0))>.01 or
                                        math.dist(spine.points[-1],(end['x'],end['y']))>.01):
            raise ValueError('混合脊线的起止点须与两个源图层中心一致')
        length = spine.length if spine else math.hypot(dx,dy)
        n = count
        if spacing:
            if spacing<.01 or length==0:
                raise ValueError('路径间距过小或源图层中心重合')
            ratio=length/spacing
            n = math.ceil(ratio-1e-10)-1 if mode=='blend' else math.floor(ratio+1e-10)
        if n<1 or n+len(result)>MAX_COPIES:
            raise ValueError('过渡层或副本总数必须在 1 至 128 之间')
        start_tangent = spine.tangent_angle(0) if spine and orient else 0.0
        for k in range(1,n+1):
            t=min(1,k*spacing/length) if spacing else k/(n+int(mode=='blend'))
            auto_angle = 0.0
            if spine:
                x,y=spine.at(t)
                if orient:
                    auto_angle = spine.tangent_angle(t) - start_tangent
            elif mode=='blend':
                x,y=x0+t*dx,y0+t*dy
            elif mode=='radial':
                cx,cy=center
                if (cx,cy)==(x0,y0) or not sweep:
                    raise ValueError('环形阵列需要半径和旋转角度')
                deg = sweep*k/(n+int(abs(sweep)==360))
                angle=math.radians(deg)
                x=cx+(x0-cx)*math.cos(angle)-(y0-cy)*math.sin(angle)
                y=cy+(x0-cx)*math.sin(angle)+(y0-cy)*math.cos(angle)
                if orient:
                    auto_angle = deg
            elif mode=='grid':
                row_idx = k // columns
                col_idx = k % columns
                row_shift = stagger * step[0] if (stagger and row_idx % 2 == 1) else 0.0
                x,y=x0+col_idx*step[0]+row_shift,y0+row_idx*step[1]
            else:
                x,y=x0+k*step[0],y0+k*step[1]
            if jitter:
                x+=rng.uniform(-jitter,jitter)
                y+=rng.uniform(-jitter,jitter)
            fraction=t if mode=='blend' else k
            width=(start['width']+t*(end['width']-start['width']))*scale**fraction
            height=(start['height']+t*(end['height']-start['height']))*scale_y**fraction
            alpha=start['opacity']+t*(end['opacity']-start['opacity'])+opacity*fraction
            color=_mix(start['rgb'],end['rgb'],t,perceptual) if mode=='blend' else start['rgb']
            result.append(dict(source=start['id'],x=number(x,-LIMIT,LIMIT),y=number(y,-LIMIT,LIMIT),
                               width=number(width,.01,LIMIT),height=number(height,.01,LIMIT),
                               angle=(rotation*fraction+auto_angle+180)%360-180,opacity=min(100,max(0,alpha)),
                               rgb=_turn(color,hue*fraction)))
            if morph:
                result[-1].update(end=end['id'],fraction=t)
    return result



class Arrangement:
    def __init__(self, app):
        self.app = app
        self.snapshot = None
        self.preview = None

    async def read(self, args, guard):
        self.snapshot = self.preview = None
        if args:
            raise ValueError('请直接读取当前选层')
        response = await asyncio.to_thread(self.app.bridge.transport.call, 'inspect', arrangement_inspect=True)
        await guard()
        observed = response['arrangement']
        target = observed['target']
        validate_target(target)
        if (not isinstance(target.get('session'),str) or not target['session'] or response.get('session')!=target['session']
                or not isinstance(observed.get('revision'),str) or not observed['revision']
                or not isinstance(observed.get('layers'),list) or not 1<=len(observed['layers'])<=16):
            raise ValueError('选层信息不完整，请重新打开工具')
        layers = [_layer(layer) for layer in observed['layers']]
        ids = {layer['id'] for layer in layers}
        saved = observed.get('saved')
        if type(observed.get('vector_sources',False)) is not bool:
            raise ValueError('矢量图层信息无效')
        if len(ids)!=len(layers) or (ids!=set(target['layer_ids']) if saved is None else
                len(target['layer_ids'])!=1 or target['active_layer_id'] in ids):
            raise ValueError('源图层和当前选择不一致')
        if saved is not None:
            required={'mode','count','spacing','columns','step','center','sweep','scale','rotate',
                      'opacity','hue','jitter','seed','perceptual'}
            if (not isinstance(saved,dict) or required-saved.keys() or
                    saved.get('morph') and not observed.get('vector_sources') or
                    ('path' in saved and (not isinstance(saved['path'],list) or not 2<=len(saved['path'])<=64))):
                raise ValueError('保存的阵列参数不完整')
            plan(layers,saved)
        observed={**observed,'layers':layers,'increment':measure_step(layers)}
        self.snapshot = copy.deepcopy(observed)
        return observed

    async def dispatch(self, action, args, guard):
        if action == 'arrange.read':
            return await self.read(args,guard)
        data = self.snapshot
        approved, self.preview = self.preview, None
        if (not data or not isinstance(args,dict) or set(args)!={'params','revision'} or
                data['revision']!=args['revision']):
            raise ValueError('阵列目标已改变，请重新读取')
        rows = plan(data['layers'],args['params'])
        if args['params'].get('morph') and not data.get('vector_sources'):
            raise ValueError('形状变形需要矢量路径')
        if action=='arrange.plan':
            self.preview = copy.deepcopy(args)
            return {'revision':data['revision'],'items':rows}
        replace_group = args['params'].get('replace_group', False)
        compare_args = {**args, 'params': {k: v for k, v in args['params'].items() if k != 'replace_group'}}
        approved_compare = ({**approved, 'params': {k: v for k, v in approved['params'].items() if k != 'replace_group'}}
                            if approved else None)
        if action!='arrange.apply' or approved_compare!=compare_args:
            raise ValueError('请先预览当前阵列参数')
        await guard()
        if self.snapshot is not data:
            raise ValueError('阵列快照已过期')
        self.snapshot = self.preview = None
        do_replace = bool(replace_group) and bool(data.get('edit_group_id'))
        payload = {**compare_args,'params':_stored_params(compare_args['params']),'items':rows}
        if do_replace:
            payload['replace_group'] = True
        result = await self.app.bridge.execute_arrangement(data['target'],payload,before_dispatch=guard)
        verb = '已更新 %d 个副本，可一次撤销' if do_replace else '已创建 %d 个副本，可一次撤销'
        return {'message':verb%len(rows),'task_id':result.get('task_id')}
