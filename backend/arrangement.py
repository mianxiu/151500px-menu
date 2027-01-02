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
    def __init__(self, points, handles=None):
        if not isinstance(points,list) or not 2 <= len(points) <= 64:
            raise ValueError('路径需要 2 至 64 个点')
        self.curves = []
        if handles is not None:
            if not isinstance(handles,list) or len(handles)!=len(points)-1:
                raise ValueError('每段贝塞尔路径需要一对控制柄')
            self.points = [point(p) for p in points]
            self.distance = [0.]
            for i, pair in enumerate(handles):
                if not isinstance(pair,list) or len(pair)!=2:
                    raise ValueError('贝塞尔控制柄格式无效')
                curve = (self.points[i],point(pair[0]),point(pair[1]),self.points[i+1])
                self.curves.append(curve)
                for j in range(32):
                    self.distance.append(self.distance[-1]+self._length(curve,j/32,(j+1)/32))
            self.length = self.distance[-1]
            if not self.length:
                raise ValueError('路径总长度为零')
            return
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

    @staticmethod
    def _velocity(curve, t):
        u=1-t
        return tuple(3*(u*u*(b-a)+2*u*t*(c-b)+t*t*(d-c)) for a,b,c,d in zip(*curve))

    @classmethod
    def _length(cls, curve, a, b):
        # Five-point Gauss–Legendre integration of the cubic's speed.
        mid,half=(a+b)/2,(b-a)/2
        return half*sum(w*math.hypot(*cls._velocity(curve,mid+half*x)) for x,w in (
            (0.,.568888888888889),(-.538469310105683,.478628670499366),(.538469310105683,.478628670499366),
            (-.906179845938664,.236926885056189),(.906179845938664,.236926885056189)))

    def _parameter(self, distance):
        # Invert arc length locally, including collinear non-uniform controls.
        i=min(len(self.distance)-2,bisect.bisect_right(self.distance,distance)-1)
        if distance>=self.length:
            while i>0 and self.distance[i]>=distance:
                i-=1
            return self.curves[i//32],1.
        curve=self.curves[i//32]
        lo=base=(i%32)/32
        hi=base+1/32
        goal=distance-self.distance[i]
        if goal==0:
            return curve,lo
        for _ in range(26):
            t=(lo+hi)/2
            if self._length(curve,base,t)<goal:
                lo=t
            else:
                hi=t
        return curve,(lo+hi)/2

    def at(self, fraction):
        distance = self.length * number(fraction,0,1)
        if self.curves:
            curve,t=self._parameter(distance)
            u=1-t
            return tuple(u**3*a+3*u*u*t*b+3*u*t*t*c+t**3*d for a,b,c,d in zip(*curve))
        i = min(len(self.points)-1,bisect.bisect_right(self.distance,distance))
        t = (distance-self.distance[i-1])/(self.distance[i]-self.distance[i-1])
        return tuple(a+(b-a)*t for a,b in zip(self.points[i-1],self.points[i]))

    def tangent_angle(self, fraction):
        distance = self.length * number(fraction,0,1)
        if self.curves:
            curve,t=self._parameter(distance)
            dx,dy=self._velocity(curve,t)
            if math.hypot(dx,dy)<1e-9:
                dx,dy=self._velocity(curve,t+(1e-6 if t<.5 else -1e-6))
            return math.degrees(math.atan2(dy,dx))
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


def _check_pins(params, segments, guides=None):
    if 'rotate_handles' in params and ('pins' not in params or type(params['rotate_handles']) is not bool):
        raise ValueError('请先配对锚点')
    if 'pins' not in params:
        return
    pins = params['pins']
    if not params.get('fit') or not isinstance(pins, list) or not 1 <= len(pins) <= 32:
        raise ValueError('轮廓拟合最多支持 32 对锚点')
    groups = {}
    for pin in pins:
        if not isinstance(pin, list) or len(pin) != 4 or not all(type(v) is int and 0 <= v < 1000000 for v in pin):
            raise ValueError('锚点配对参数无效')
        i, j, a, b = pin
        if i >= segments or j >= 2048 or guides is not None and (
                i >= len(guides) or j >= len(guides[i]) or not guides[i][j]):
            raise ValueError('锚点所在的轮廓已改变，请重读选层')
        groups.setdefault((i, j), []).append((a, b))
    for links in groups.values():
        if len(links) < 2:
            continue
        links.sort()
        steps = list(zip(links, links[1:] + links[:1]))
        if any((b[k] - a[k]) % 1000000 < 50 for a, b in steps for k in (0, 1)):
            raise ValueError('配对锚点不能重合')
        if sum(b[1] < a[1] for a, b in steps) != 1:
            raise ValueError('配对顺序交叉，请沿轮廓依次配对')


def _check_guides(guides, contours):
    if not isinstance(guides, list) or not contours or len(guides) != len(contours):
        raise ValueError('锚点预览无效')
    for segment, preview in zip(guides, contours):
        if not isinstance(segment, list) or len(segment) != len(preview):
            raise ValueError('锚点轮廓无效')
        for pair in segment:
            if pair is None:
                continue
            if not isinstance(pair, list) or len(pair) != 2:
                raise ValueError('配对轮廓无效')
            for side in pair:
                if not isinstance(side, list) or not 2 <= len(side) <= 256:
                    raise ValueError('轮廓节点数无效')
                last = -1
                for row in side:
                    if (not isinstance(row, list) or len(row) != 7 or type(row[0]) is not int or
                            not last < row[0] < 1000000 or
                            not all(type(v) in (int, float) and -1e7 <= v <= 1e7 for v in row[1:])):
                        raise ValueError('配对锚点坐标无效')
                    last = row[0]


def _key_spans(layers, knots, count, spacing, spine):
    """Reserve one slot per key, distributing the others by original arc fraction."""
    spans=[]
    left=0
    for right in range(1,len(knots)):
        if not float(knots[right]).is_integer():
            continue
        total=count
        if spacing:
            if spacing<.01:
                raise ValueError('路径间距过小')
            length=spine.length if spine else math.hypot(layers[right]['x']-layers[left]['x'],
                                                        layers[right]['y']-layers[left]['y'])
            total=math.ceil(length/spacing-1e-10)-1
        if total<right-left-1 or total>MAX_COPIES:
            raise ValueError('过渡层数需容纳全部关键形状，请增加数量或减小间距')
        slot=0
        for i in range(left+1,right+1):
            ideal=round((knots[i]-knots[left])*(total+1))
            end=min(total+1-(right-i), max(slot+1,ideal))
            spans.append(end-slot-1)
            slot=end
        left=right
    if not sum(spans) or sum(spans)+len(knots)-1-knots[-1]>MAX_COPIES:
        raise ValueError('请为关键形状之间至少留一个自动过渡层，总数不超过 128')
    return spans


def plan(layers, params, knots=None):
    if not isinstance(layers,list) or not 1<=len(layers)<=16 or not isinstance(params,dict):
        raise ValueError('请选择 1 至 16 个有效源图层')
    layers = [_layer(layer) for layer in layers]
    if len({layer['id'] for layer in layers})!=len(layers):
        raise ValueError('源图层重复')
    if params.keys()-{'mode','count','spacing','columns','rows','step','center','sweep','scale','scale_y','rotate',
                      'opacity','hue','jitter','seed','path','perceptual','morph','stagger','orient','gap_mode','replace_group',
                      'fit','include_sources','smart_object','pins','rotate_handles','handles','group_sources'}:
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
    fit = params.get('fit',False)
    include = params.get('include_sources',False)
    if (any(type(params.get(k,False)) is not bool for k in ('fit','include_sources','smart_object'))
            or fit and not morph or include and not fit):
        raise ValueError('包含源形状副本需要启用轮廓拟合')
    _check_pins(params, len(layers)-1)
    if 'group_sources' in params and (type(params['group_sources']) is not bool or
            params['group_sources'] and (include or params.get('smart_object'))):
        raise ValueError('原图层入组时不能同时生成首尾副本或智能对象')
    path = params.get('path',[])
    if knots and (not fit or not params.get('group_sources') or len(knots)!=len(layers)):
        raise ValueError('关键形状需要使用原阵列组的轮廓拟合')
    if not isinstance(path,list) or path and (mode not in ('path','blend') or (knots[-1]>1 if knots else len(layers)>2)):
        raise ValueError('路径脊线适用于单层阵列或双层混合')
    if 'handles' in params and (not path or not isinstance(params['handles'],list)):
        raise ValueError('控制柄需要一条有效路径')
    spine = Spine(path,params.get('handles')) if path or mode=='path' else None
    if spacing and not spine and mode!='blend':
        raise ValueError('间距选项适用于路径和混合')
    result = []
    spans=_key_spans(layers,knots,count,spacing,spine) if knots else None
    if mode=='blend' and spine and (math.dist(spine.points[0],(layers[0]['x'],layers[0]['y']))>.01 or
                                    math.dist(spine.points[-1],(layers[-1]['x'],layers[-1]['y']))>.01):
        raise ValueError('混合脊线的起止点须与两个源图层中心一致')
    for index in range(max(1,len(layers)-1)):
        start = layers[index]
        end = layers[index+1] if mode=='blend' else start
        x0,y0 = start['x'],start['y']
        dx,dy = end['x']-x0,end['y']-y0
        length = spine.length if spine else math.hypot(dx,dy)
        n = count
        if spans:
            n=spans[index]
            if not n:
                continue
        elif spacing:
            if spacing<.01 or length==0:
                raise ValueError('路径间距过小或源图层中心重合')
            ratio=length/spacing
            n = math.ceil(ratio-1e-10)-1 if mode=='blend' else math.floor(ratio+1e-10)
        if include:
            result.append(dict(source=start['id'],original=True,angle=0,
                               **{k:v for k,v in start.items() if k!='id'}))
        if n<1 or n+len(result)+int(include)>MAX_COPIES:
            raise ValueError('过渡层或副本总数必须在 1 至 128 之间')
        start_tangent = spine.tangent_angle(0) if spine and orient else 0.0
        for k in range(1,n+1):
            t=min(1,k*spacing/length) if spacing and not spans else k/(n+int(mode=='blend'))
            auto_angle = 0.0
            if spine:
                u=t if not spans else knots[index]+t*(knots[index+1]-knots[index])
                x,y=spine.at(u)
                if spans:
                    # Honour the actual edited centres even if moving a point
                    # shifted the layer's bounding box away from the old curve.
                    ax,ay=spine.at(knots[index])
                    bx,by=spine.at(knots[index+1])
                    x+=(1-t)*(x0-ax)+t*(end['x']-bx)
                    y+=(1-t)*(y0-ay)+t*(end['y']-by)
                if orient:
                    auto_angle = spine.tangent_angle(u) - start_tangent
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
    if include:
        result.append(dict(source=end['id'],original=True,angle=0,
                           **{k:v for k,v in end.items() if k!='id'}))
    return result



class Arrangement:
    def __init__(self, app):
        self.app = app
        self.snapshot = None
        self.preview = None

    async def read(self, args, guard):
        prior=self.snapshot
        self.snapshot = self.preview = None
        inspect={'arrangement_inspect':True}
        if args:
            if (not prior or set(args)!={'revision','keys','params'} or args['revision']!=prior['revision'] or
                    not prior.get('relays') or not isinstance(args['keys'],list) or
                    any(type(k) is not int or k not in {r['id'] for r in prior['relays']} for k in args['keys']) or
                    len(set(args['keys']))!=len(args['keys']) or not isinstance(args['params'],dict)):
                raise ValueError('中间层选择已过期，请重读选层')
            inspect['arrangement_keys']={'revision':args['revision'],'keys':args['keys']}
        response = await asyncio.to_thread(self.app.bridge.transport.call, 'inspect', **inspect)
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
        if args and (target!=prior['target'] or observed.get('keys')!=args['keys'] or
                     observed.get('relays')!=prior['relays']):
            raise ValueError('阵列组已改变，请重新读取')
        knots=None
        if 'relays' in observed:
            keys=observed.get('keys')
            relays=observed['relays']
            at=observed.get('knots')
            if (not isinstance(saved,dict) or not saved.get('group_sources') or not saved.get('fit') or
                    not isinstance(relays,list) or not 1<=len(relays)<=128 or
                    any(not isinstance(r,dict) or type(r.get('id')) is not int or r['id']<=0 or
                        type(r.get('changed')) is not bool or
                        any(type(r.get(v)) not in (int,float) or not -LIMIT<=r[v]<=LIMIT for v in ('x','y'))
                        for r in relays) or
                    len({r['id'] for r in relays})!=len(relays) or
                    not isinstance(keys,list) or not all(type(k) is int for k in keys) or len(keys)!=len(set(keys)) or
                    not isinstance(observed.get('stored_ids'),list) or not 2<=len(observed['stored_ids'])<=16 or
                    not isinstance(at,list) or len(at)!=len(layers) or not at or at[0]!=0 or
                    any(type(v) not in (int,float) or not 0<=v<=15 for v in at) or
                    any(not a<b<=math.floor(a)+1 for a,b in zip(at,at[1:])) or
                    at[-1]<1 or at[-1]!=len(layers)-1-len(keys) or
                    {r['id'] for r in relays}&ids!=set(keys) or
                    {l['id'] for l,v in zip(layers,at) if not float(v).is_integer()}!=set(keys)):
                raise ValueError('关键形状与阵列图层不匹配')
            knots=at if keys else None
            # Pin indices only mean something for the same two source IDs.
            old=[l['id'] for l in prior['layers']] if args else observed['stored_ids']
            new=[l['id'] for l in layers]
            if args:
                saved=_stored_params(args['params'])
                observed['saved']=saved
            if new!=old and saved.get('pins'):
                _check_pins(saved,len(old)-1)
                pairs=list(zip(new,new[1:]))
                links=[]
                for index,*values in saved['pins']:
                    pair=(old[index],old[index+1])
                    if pair in pairs:
                        links.append([pairs.index(pair),*values])
                if links:
                    saved['pins']=links
                else:
                    saved.pop('pins')
                    saved.pop('rotate_handles',None)
                observed['pins_reset']=True
            if knots and type(saved.get('count')) is int:
                minimum=max(sum(i<v<i+1 for v in at) for i in range(int(at[-1])))
                saved['count']=max(saved['count'],minimum,len(keys)//int(at[-1])+1)
                if saved.get('spacing'):
                    # A newly protected key must never make the group impossible
                    # to reopen, even when a spacing setting leaves no free slot.
                    try:
                        plan(layers,saved,knots)
                    except ValueError:
                        saved['spacing']=0
        if type(observed.get('modifier',False)) is not bool:
            raise ValueError('阵列编辑信息无效')
        images=observed.get('images',[])
        if not isinstance(images,list) or len(images)>len(layers):
            raise ValueError('阵列预览数量无效')
        seen=set()
        for image in images:
            if (not isinstance(image,dict) or type(image.get('id')) is not int or
                    image['id'] not in ids or image['id'] in seen or
                    not isinstance(image.get('pixels'),list) or
                    len(image['pixels'])!=number(image.get('width'),1,160,integer=True)*number(image.get('height'),1,160,integer=True) or
                    not all(type(c) is int and 0<=c<=4294967295 for c in image['pixels'])):
                raise ValueError('阵列预览图层或像素无效')
            seen.add(image['id'])
        if type(observed.get('vector_sources',False)) is not bool:
            raise ValueError('矢量图层信息无效')
        contours=observed.get('fit_preview')
        if contours is not None:
            if (not observed.get('vector_sources') or not isinstance(contours,list) or
                    len(contours)!=len(layers)-1 or any(not isinstance(pair,list) or not pair or
                    not all(isinstance(loop,list) and len(loop)>=3 for loop in pair) or
                    sum(map(len,pair))>2048 for pair in contours)):
                raise ValueError('轮廓预览无效')
            for pair in contours:
                for loop in pair:
                    for xy in loop:
                        if (not isinstance(xy,list) or len(xy)!=4 or
                                not all(type(v) in (float,int) and -4<=v<=4 for v in xy)):
                            raise ValueError('轮廓坐标无效')
        if 'fit_guides' in observed:
            _check_guides(observed['fit_guides'], contours)
        if len(ids)!=len(layers) or (ids!=set(target['layer_ids']) if saved is None else
                len(target['layer_ids'])!=1 or target['active_layer_id'] in ids):
            raise ValueError('源图层和当前选择不一致')
        if saved is not None:
            if observed.get('edit_group_id') and observed['edit_group_id']!=target['active_layer_id']:
                raise ValueError('阵列组与当前选择不一致')
            required={'mode','count','spacing','columns','step','center','sweep','scale','rotate',
                      'opacity','hue','jitter','seed','perceptual'}
            if (not isinstance(saved,dict) or required-saved.keys() or
                    saved.get('morph') and not observed.get('vector_sources') or
                    ('path' in saved and (not isinstance(saved['path'],list) or not 2<=len(saved['path'])<=64))):
                raise ValueError('保存的阵列参数不完整')
            if saved.get('group_sources'):
                if not observed.get('modifier') or not observed.get('edit_group_id'):
                    raise ValueError('请选择已保存的原阵列组')
                # The original endpoints may have been moved in Photoshop.
                if saved.get('path'):
                    saved['path'][0]=[layers[0]['x'],layers[0]['y']]
                    if saved['mode']=='blend':
                        saved['path'][-1]=[layers[-1]['x'],layers[-1]['y']]
            plan(layers,saved,knots)
            _check_pins(saved, len(layers)-1, observed.get('fit_guides', []))
        observed={**observed,'layers':layers,'increment':measure_step(layers)}
        self.snapshot = copy.deepcopy({k:v for k,v in observed.items() if k!='images'})
        return observed

    async def dispatch(self, action, args, guard):
        if action == 'arrange.read':
            return await self.read(args,guard)
        data = self.snapshot
        approved, self.preview = self.preview, None
        if (not data or not isinstance(args,dict) or set(args)!={'params','revision'} or
                data['revision']!=args['revision']):
            raise ValueError('阵列目标已改变，请重新读取')
        rows = plan(data['layers'],args['params'],data.get('knots') if data.get('keys') else None)
        if (args['params'].get('group_sources') or args['params'].get('handles')) and not data.get('modifier'):
            raise ValueError('阵列修改器需要加载新版插件')
        _check_pins(args['params'], len(data['layers'])-1, data.get('fit_guides', []))
        if args['params'].get('morph') and not data.get('vector_sources'):
            raise ValueError('形状变形需要矢量路径')
        if args['params'].get('fit') and not data.get('fit_preview'):
            raise ValueError(data.get('fit_error') or '请重新读取可拟合的闭合形状')
        if args['params'].get('smart_object') and data.get('smart_output') is not True:
            raise ValueError('生成智能对象需要重新加载新版插件')
        if action=='arrange.plan':
            self.preview = copy.deepcopy(args)
            return {'revision':data['revision'],'items':rows}
        replace_group = args['params'].get('replace_group', False)
        compare_args = {**args, 'params': {k: v for k, v in args['params'].items() if k != 'replace_group'}}
        approved_compare = ({**approved, 'params': {k: v for k, v in approved['params'].items() if k != 'replace_group'}}
                            if approved else None)
        if action!='arrange.apply' or approved_compare!=compare_args:
            raise ValueError('请先预览当前阵列参数')
        managed=args['params'].get('group_sources',False)
        if (replace_group and (not data.get('edit_group_id') or args['params'].get('smart_object') or
                bool((data.get('saved') or {}).get('group_sources'))!=managed) or
                managed and data.get('saved') and not replace_group):
            raise ValueError('请确认要更新的阵列组及其源图层')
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
        if args['params'].get('smart_object'):
            verb = '已生成智能对象，内含 %d 个副本，可一次撤销'
        return {'message':verb%len(rows),'task_id':result.get('task_id')}
