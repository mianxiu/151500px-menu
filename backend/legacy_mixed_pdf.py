"""Reconstruct an authenticated historical mixed list with local DirectWrite faces."""
from collections import defaultdict
import ctypes
from dataclasses import dataclass
from io import BytesIO
import json
import math
from pathlib import Path
import re
import struct
import subprocess
import unicodedata

from pypdf import PdfReader, PdfWriter
from pypdf.generic import DictionaryObject, NameObject

from . import text_list
from .paths import ROOT, menu_host_command
from .windows_font_subset import embed_truetype, pdf_stream, sfnt_tables, verify_embedded_font


def require(value):
    if not value:
        raise ValueError('原 PDF 的字体、行列或字符位置无法完整复核')


@dataclass(frozen=True)
class Style:
    font: str
    em: float
    leading: float
    rgb: tuple
    tracking: float = 0.
    bold: bool = False
    italic: bool = False


@dataclass(frozen=True)
class Span:
    text: str
    style: Style


@dataclass(frozen=True)
class Cell:
    ch: str
    advance: float
    style: Style


def css_units(value, dpi):
    if isinstance(value, dict):
        unit = value['_unit']
        require(unit in ('pixelsUnit', 'pointsUnit'))
        return value['_value'] * 96 / (72 if unit == 'pointsUnit' else dpi)
    return value * 96 / dpi


def inherited(value):
    if 'baseParentStyle' not in value:
        return value
    return {**inherited(value['baseParentStyle']), **value}


def latin_clusters(text):
    """Keep an authored Latin accent and its base together for line breaking."""
    clusters=[]
    for ch in text:
        if unicodedata.combining(ch):
            require(clusters and len(clusters[-1])==1 and clusters[-1].isascii() and clusters[-1].isalpha())
            cluster=clusters[-1]+ch
            glyph=unicodedata.normalize('NFC',cluster)
            require(len(glyph)==1 and 0xc0<=ord(glyph)<=0x24f and unicodedata.normalize('NFD',glyph)==cluster)
            clusters[-1]=cluster
        else:
            clusters.append(ch)
    return clusters


def display(text):
    # Keep all other encodings, including canonically equivalent CJK punctuation.
    if len(text)<2:return text
    return re.sub(r'[A-Za-z][\u0300-\u036f]',lambda pair:unicodedata.normalize('NFC',pair[0]),text)


def rows(model):
    canvas = model['canvas']
    dpi = canvas['resolution']
    raw = model['layer']['text']
    require(canvas['mode'] == 'RGB' and canvas['depth'] == 8 and canvas['profile']=='sRGB IEC61966-2.1'
            and len(raw['textShape']) == 1)
    listing=text_list.read(model['layer']['xmp']) is not None
    shape = raw['textShape'][0]
    require(raw['orientation']['_value']=='horizontal' and raw['warp']['warpStyle']['_value']=='warpNone'
            and shape['char']['_value'] in ('box','paint') and shape.get('columnCount',1)==shape.get('rowCount',1)==1)
    trans = raw.get('transform', {})
    require(all(abs(trans.get(k,v)-v)<1e-6 for k,v in [('xx',1),('yy',1),('xy',0),('yx',0)]))
    text = raw['textKey']
    # Decomposed Latin accents require proof that the original font and PDF
    # drew one canonical glyph for the same two authored characters.
    require(all(c in '\r\t' or 0x20<=ord(c)<=0x7e or 0xc0<=ord(c)<=0x24f and len(unicodedata.normalize('NFD',c))==2 or
                0x300<=ord(c)<=0x36f or 0x3000<=ord(c)<=0x303f or
                0x3400<=ord(c)<=0x9fff or 0xff01<=ord(c)<=0xff60 or
                0x2000<=ord(c)<=0x2bff and unicodedata.category(c)[0] in ('P','S') for c in text))
    lines = []
    start = 0
    fonts = raw['textStyleRange']
    for line in text.split('\r'):
        found = re.fullmatch(r'( *)([^\s]+)\t(.+)', line) if listing else None
        require(not listing or not line or found and len(found[1])%4==0)
        marker,body=(found[2],found[3]) if found else ('',line)
        require('\t' not in body)
        body_at=start+found.start(3) if found else min(start,len(text)-1)
        end = start + len(line)
        para = inherited(next(p['paragraphStyle'] for p in raw['paragraphStyleRange'] if p['from']<=start<p['to']))
        require(para.get('align',{}).get('_value','left')=='left')
        def style_at(run):
            v=inherited(run)
            name=v['fontPostScriptName']
            require(re.fullmatch('[a-zA-Z0-9_-]{1,128}',name) and v.get('fontAvailable') is not False
                    and v.get('horizontalScale',100)==v.get('verticalScale',100)==100
                    and all(type(v.get(k,False)) is bool for k in ('syntheticItalic','syntheticBold')))
            em=css_units(v['size'],dpi)
            lead=em*para.get('autoLeading',120)/100 if v.get('autoLeading',True) else css_units(v['leading'],dpi)
            col=v.get('color',{})
            require(col.get('_obj') in (None,'RGBColor') and 0<em<=2000 and 0<lead<=4000)
            rgb=tuple(n/255 for n in [col.get('red',0),col.get('grain',col.get('green',0)),col.get('blue',0)])
            require(all(0<=v<=1 for v in rgb))
            tracking=v.get('tracking',0)
            require(type(tracking) in (int,float) and abs(tracking)<=1000)
            return Style(name,em,lead,rgb,tracking*em/1000,v.get('syntheticBold',False),v.get('syntheticItalic',False))
        spans=[]
        for run in fonts:
            left=max(body_at,run['from']);right=min(end,run['to'])
            if left<right:spans.append(Span(text[left:right],style_at(run['textStyle'])))
        if not body:
            ref=next(run for run in fonts if run['from']<=body_at<run['to'])
            spans=[Span('',style_at(ref['textStyle']))]
        require(spans and ''.join(s.text for s in spans)==body)
        anchor=spans[0].style
        marker_style=anchor
        if any(ord(ch)>127 for ch in marker):
            marker_style=Style('SegoeUISymbol',anchor.em,anchor.leading,anchor.rgb,anchor.tracking,anchor.bold,anchor.italic)
        lines.append((min(5,len(found[1])//4) if found else 0,Span(marker,marker_style),spans,
                      css_units(para.get('spaceBefore',0),dpi),css_units(para.get('spaceAfter',0),dpi)))
        start=end+1
    return lines


def directwrite(parts,directory,exe,canonical=False):
    require(len(parts)<=32)
    faces={}
    for font,values in parts.items():
        chunks=list(dict.fromkeys(values))
        request={'font':font,'directory':str(directory),'unicode_runs':[[ord(ch) for ch in display(v)] for v in chunks]}
        if canonical:request['pair_kerning']=True
        payload=json.dumps(request).encode('ascii')
        require(len(payload)<=65536)
        cmd=[*exe,'--legacy-list-glyphs'] if isinstance(exe,(list,tuple)) else [str(exe),'--legacy-list-glyphs']
        proc=subprocess.run(cmd,input=payload,stdout=subprocess.PIPE,stderr=subprocess.PIPE,
                            creationflags=subprocess.CREATE_NO_WINDOW,timeout=10)
        require(not proc.returncode and 0<len(proc.stdout)<=32*1024*1024)
        data=json.loads(proc.stdout)
        require(data['font']==font and len(data['positions'])==len(chunks) and (not canonical or data.get('pair_kerning') is True))
        data['positions']=dict(zip(chunks,data['positions'],strict=True))
        faces[font]=data
    return faces


def quantize(value):
    return math.floor(value*64+.5)/64


def glyph_size(em):
    return math.floor(em*100+.00001)/100


def position(model,paragraphs,faces,strut):
    canvas=model['canvas'];raw=model['layer']['text'];dpi=canvas['resolution']
    shape=raw['textShape'][0];anchor=raw['textClickPoint']
    if shape.get('char',{}).get('_value')=='paint':
        width=(100-anchor['horizontal']['_value'])*canvas['width']*.96/dpi
        height=(100-anchor['vertical']['_value'])*canvas['height']*.96/dpi
    else:
        rect=shape['bounds']
        width=css_units(rect['right'],dpi)-css_units(rect['left'],dpi)
        height=css_units(rect['bottom'],dpi)-css_units(rect['top'],dpi)
    require(all(anchor[k]['_unit']=='percentUnit' for k in ('horizontal','vertical')))
    x0=quantize(anchor['horizontal']['_value']*canvas['width']*.96/dpi)
    y0=quantize(anchor['vertical']['_value']*canvas['height']*.96/dpi)
    def cells(run):
        if not run.text:return []
        widths=faces[run.style.font]['positions'][run.text]
        return [Cell(char,w*glyph_size(run.style.em)/1000+run.style.tracking,run.style) for char,w in zip(latin_clusters(run.text),widths,strict=True)]
    def linebox(face,em,leading):
        ceilhalf=lambda x:math.floor(x+.5)
        a=ceilhalf(em*face['ascent']/face['em']);d=ceilhalf(em*face['descent']/face['em'])
        lead=quantize(leading);top=a+math.floor((lead-a-d)/2)
        return top,lead-top
    columns=defaultdict(float)
    for level,marker,spans,_,_ in paragraphs:
        if marker.text:
            # Inline bounding boxes use the enclosing 1/64-CSS-pixel width;
            # flex sizing and padding then truncate to CSS layout units.
            width64=math.ceil(sum(c.advance for c in cells(marker))*64-1e-6)
            columns[level]=max(columns[level],width64/64+spans[0].style.em/2)
    positions=[];y=y0;previous_margin=0
    def put(items,x,baseline):
        origin=x
        previous=None
        for cell in items:
            if previous is not None and previous!=cell.style:
                # A new HTML inline fragment begins at the previous fragment's
                # enclosing 1/64-CSS-pixel advance. Within a run keep full precision.
                x=origin+math.ceil((x-origin)*64-1e-6)/64
                origin=x
            positions.append((cell.ch,cell.style,x,baseline))
            x+=cell.advance;previous=cell.style
    for level,marker,spans,before,after in paragraphs:
        ref=spans[0].style
        margin=quantize(before)
        y+=max(0,previous_margin,margin)+min(0,previous_margin,margin)
        indent=quantize(level*ref.em*2);column=math.floor(columns[level]*64+.00001)/64
        x=x0+indent+column;available=width-indent-column
        mark=cells(marker);content=[c for span in spans for c in cells(span)]
        wrapped=wrap(content,available) if content else [[]]
        for n,line in enumerate(wrapped):
            styles={v.style for v in line}
            if not n and marker.text:styles.add(marker.style)
            boxes=[linebox(strut,ref.em,ref.leading)]
            boxes.extend(linebox(faces[s.font],s.em,s.leading) for s in styles)
            top=max(b[0] for b in boxes);bottom=max(b[1] for b in boxes)
            baseline=math.floor(y+top+.5)
            if not n:
                padding=math.floor(ref.em*32+.00001)/64
                marker_width=math.ceil(sum(c.advance for c in mark)*64-1e-6)/64
                put(mark,x-padding-marker_width,baseline)
            put(line,x,baseline);y+=top+bottom
        previous_margin=quantize(after)
    require(y+previous_margin<=y0+height+1 and len(positions)<=20000)
    return positions


def line_breaks(text):
    # Windows ICU provides Unicode line-breaking, including CJK paired punctuation.
    lib=ctypes.CDLL('icu.dll',winmode=0x800)
    open_iter=lib.ubrk_open
    open_iter.argtypes=[ctypes.c_int,ctypes.c_char_p,ctypes.c_void_p,ctypes.c_int,ctypes.POINTER(ctypes.c_int)]
    open_iter.restype=ctypes.c_void_p
    lib.ubrk_next.argtypes=[ctypes.c_void_p];lib.ubrk_next.restype=ctypes.c_int
    lib.ubrk_close.argtypes=[ctypes.c_void_p]
    encoded=text.encode('utf-16le');err=ctypes.c_int()
    it=open_iter(2,b'zh',encoded,len(encoded)//2,ctypes.byref(err))
    try:
        require(it and err.value<=0)
        result=set()
        while True:
            at=lib.ubrk_next(it)
            if at==-1:return result
            require(0<at<=len(text) and at not in result);result.add(at)
    finally:
        if it:lib.ubrk_close(it)


def wrap(cells, available):
    require(available>0)
    breaks=line_breaks(''.join(display(c.ch) for c in cells))
    result=[];start=0
    while start<len(cells):
        total=0;last=None;end=start
        while end<len(cells):
            c=cells[end]
            if total+c.advance>available and c.ch!=' ':
                break
            total+=c.advance;end+=1
            if end in breaks:last=end
        if end<len(cells):
            if last and last>start:end=last
            else:require(end>start and not (cells[end-1].ch.isascii() and cells[end].ch.isascii()))
        require(end>start)
        result.append(cells[start:end]);start=end
    return result


def font_codes(font):
    sub=font['/Subtype']
    require(sub in ('/Type0','/Type3'))
    width=2 if sub=='/Type0' else 1
    if width==2:require(font['/Encoding']=='/Identity-H')
    cmap=font['/ToUnicode'].get_data().decode('ascii')
    result={}
    for block,kind,body in re.findall(r'(\d+)\s+begin(bfchar|bfrange)\s+(.*?)endbf(?:char|range)',cmap,re.S):
        records=body.strip().splitlines();require(len(records)==int(block))
        for record in records:
            m=re.findall(r'<([0-9a-fA-F]+)>',record)
            require(len(m)==(2 if kind=='bfchar' else 3) and len(m[0])==width*2 and len(m[-1])==4)
            lo=int(m[0],16);hi=lo if kind=='bfchar' else int(m[1],16);first=int(m[-1],16)
            require(0<=lo<=hi<256**width and len(result)+hi-lo<32768 and first+hi-lo<=65535)
            for c in range(lo,hi+1):result[c]=chr(first+c-lo)
    require(result)
    widths={}
    if width==1:
        start=font['/FirstChar'];widths={start+i:float(n) for i,n in enumerate(font['/Widths'])}
        default=None
    else:
        child=font['/DescendantFonts'][0].get_object()
        require(child['/Subtype']=='/CIDFontType2' and '/FontFile2' in child['/FontDescriptor'])
        it=iter(child.get('/W',[]));default=float(child.get('/DW',1000))
        for lo in it:
            entry=next(it)
            if isinstance(entry,list):widths.update({lo+i:float(n) for i,n in enumerate(entry)})
            else:
                w=float(next(it));require(0<=lo<=entry<=65535)
                widths.update({i:w for i in range(lo,entry+1)})
    return width,result,widths,default


def read_page(data):
    reader=PdfReader(BytesIO(data),strict=True)
    require(not reader.is_encrypted and len(reader.pages)==1)
    page=reader.pages[0];height=float(page.mediabox.height)
    require(not page.rotation and page.user_unit==1 and not page.get('/Annots') and not page.get('/AA'))
    fontset=page['/Resources']['/Font']
    require(1<=len(fontset)<=32)
    metrics={k:font_codes(v.get_object()) for k,v in fontset.items()}
    content=page.get_contents()
    require(content is not None and len(content.get_data())<=4*1024*1024)
    # Axis-aligned PDF CTM and text line/current matrices. Td moves the
    # line origin, independently of how many glyphs the preceding Tj showed.
    m=(1.,1.,0.,0.);stack=[];rgb=(0.,0.,0.);font=None;size=None;cells=[]
    sx=sy=1.;skew=x=y=px=0.;marked=[]
    for args,op in content.operations:
        if op==b'q':stack.append((m,rgb))
        elif op==b'Q':m,rgb=stack.pop()
        elif op==b'cm':
            a,b,c,d,e,f=map(float,args);require(b==c==0)
            ax,dy,tx,ty=m;m=(ax*a,dy*d,ax*e+tx,dy*f+ty)
        elif op==b're':
            x0,y0,w,h=map(float,args)
            xs=sorted((m[0]*x0+m[2],m[0]*(x0+w)+m[2]))
            ys=sorted((m[1]*y0+m[3],m[1]*(y0+h)+m[3]))
            require(xs[0]<=.25 and ys[0]<=.25 and xs[1]>=float(page.mediabox.width)-.25 and ys[1]>=height-.25)
        elif op==b'gs':
            state=page['/Resources']['/ExtGState'][args[0]]
            require(set(state)<=set(('/Type','/CA','/ca','/BM')) and float(state.get('/ca',1))==float(state.get('/CA',1))==1
                    and state.get('/BM','/Normal')=='/Normal')
        elif op==b'rg':rgb=tuple(map(float,args))
        elif op==b'g':rgb=(float(args[0]),)*3
        elif op in (b'BDC',b'BMC'):
            require(len(marked)<64)
            actual=args[1].get('/ActualText') if op==b'BDC' and isinstance(args[1],dict) else None
            if actual is not None:
                require(isinstance(actual,str) and len(actual)==2 and latin_clusters(actual)==[actual]
                        and all(scope is None for scope in marked))
            marked.append([actual,False] if actual is not None else None)
        elif op==b'EMC':
            scope=marked.pop()
            require(scope is None or scope[1])
        elif op==b'Tf':font,size=args[0],float(args[1])
        elif op==b'Tm':
            sx,b,skew,sy,x,y=map(float,args);require(b==0 and sx and sy);px=x
        elif op==b'Td':
            x+=sx*float(args[0])+skew*float(args[1]);y+=sy*float(args[1]);px=x
        elif op in (b'TJ',b'Tj'):
            require(font is not None and size is not None)
            count,cmap,widths,default=metrics[font]
            for chunk in (args[0] if op==b'TJ' else args):
                if isinstance(chunk,(float,int)):px-=float(chunk)*size*sx/1000;continue
                raw=chunk.original_bytes if hasattr(chunk,'original_bytes') else bytes(chunk)
                require(len(raw)%count==0)
                for i in range(0,len(raw),count):
                    code=int.from_bytes(raw[i:i+count],'big');ch=cmap[code]
                    scope=next((v for v in reversed(marked) if v is not None),None)
                    if scope is not None:
                        require(not scope[1] and ch==display(scope[0]))
                        ch=scope[0];scope[1]=True
                    w=widths.get(code,default);require(w is not None)
                    cells.append((ch,font,abs(size*sx*m[0])/.75,rgb,(m[0]*px+m[2])/.75,(height-m[1]*y-m[3])/.75,skew*m[0]/(sy*m[1])))
                    px+=w*size*sx/1000
        else:require(op in (b'BT',b'ET',b'W',b'W*',b'n',b'RG',b'G'))
    require(cells and len(cells)<=20000 and not stack and not marked)
    return page,cells


def source_color_matches(planned,observed,pdfl):
    for expected,actual in zip(planned,observed,strict=True):
        if abs(expected-actual)<.0002:continue
        if not pdfl or abs(round(round(expected,4),3)-actual)>1e-8:return False
    return True


def source_faces(positions,observed,page,faces):
    from .legacy_list_pdf import _encoding,_outline
    require(len(positions)==len(observed))
    mapping={}
    # PDFL rounds the Skia RGB operator to three decimal places when Photoshop
    # embeds the original page. A one-channel 8-bit style change remains distinct.
    pdfl=str((page.pdf.metadata or {}).get('/Producer','')).startswith('Adobe PDF Library ')
    for (char,style,x,y),(original,font,em,rgb,ox,oy,skew) in zip(positions,observed,strict=True):
        require(char==original and abs(glyph_size(style.em)-em)<.025 and abs(x-ox)<.08 and abs(y-oy)<.03 and
                source_color_matches(style.rgb,rgb,pdfl) and abs(skew-(.25 if style.italic else 0))<.0001)
        require(mapping.setdefault((style.font,style.bold),font)==font)
    require(len(set(mapping.values()))==len(mapping))
    for (postscript,bold),key in mapping.items():
        font=page['/Resources']['/Font'][key]
        face=faces[postscript]
        width,codes,widths,default=font_codes(font)
        if width==2:
            require(not bold and face['truetype'] and font['/BaseFont'].split('+')[-1].lstrip('/')==postscript)
            verify_embedded_font(font,face,codes)
        else:require(bold or not face['truetype'])
        encoding=_encoding(font) if width==1 else None
        for code,char in codes.items():
            g=face['glyphs'].get(str(ord(char)))
            if g is None:continue
            # CID widths can be rounded to integral thousandths at embedding.
            require(abs(g['width']-widths.get(code,default))<(1.01 if width==2 else .03))
            if encoding:
                path=font['/CharProcs'][encoding[code]].get_data()
                require(len(path)<=1000000)
                embedded=_outline(path.decode('ascii'))
                if bold:
                    # Reuse the authenticated synthetic outline only for known
                    # glyphs. A base face outline cannot replace its bold stroke.
                    require(embedded and not font.get('/Resources') and embedded[-1][0] in ('f','f*'))
                else:require(embedded==_outline(g['path']))
    return mapping


def write_page(page,positions,faces,mapping):
    from .legacy_list_pdf import _extend_font
    writer=PdfWriter()
    width, height = float(page.mediabox.width), float(page.mediabox.height)
    p=writer.add_blank_page(width, height)
    resources=DictionaryObject();fonts=DictionaryObject();resources[NameObject('/Font')]=fonts
    p[NameObject('/Resources')]=resources
    symbols={}
    for font_index,((name,bold),key) in enumerate(mapping.items()):
        font=page['/Resources']['/Font'][key];face=faces[name];resource=NameObject('/L'+str(font_index))
        characters={display(ch) for ch,s,_,_ in positions if (s.font,s.bold)==(name,bold)}
        if face['truetype'] and not bold:
            fonts[resource]=embed_truetype(writer,face,font)
            symbols[name,bold]=(resource,{ch:f'{ord(ch):04X}' for ch in characters})
        else:
            f=font.clone(writer);_,codes,_,_=font_codes(font)
            existing={ch:code for code,ch in codes.items()};added={}
            require(not bold or characters<=existing.keys())
            available=iter(sorted(set(range(max(1,font['/FirstChar']),256))-set(codes)))
            for ch in sorted(characters-existing.keys()):
                code=next(available,None);require(code is not None)
                existing[ch]=code;added[ch]=face['glyphs'][str(ord(ch))]
            _extend_font(f,writer,existing,added)
            fonts[resource]=f.indirect_reference
            symbols[name,bold]=(resource,{ch:f'{code:02X}' for ch,code in existing.items()})
    # Skia expresses the PDF scale as these two matrices. Combining them
    # changes hinting at exact pixel boundaries in a TrueType text run.
    # The published renderer clips to the whole page before scaling text.
    # Preserve that clip so PDFL uses the same rasterization at glyph edges.
    scale = .23999999
    ops = [f'q {scale} 0 0 {-scale} 0 {height:.7f} cm',
           f'0 0 {width / scale:.7f} {height / scale:.7f} re W* n',
           '3.125 0 0 3.125 0 0 cm']
    for ch,sty,x,y in positions:
        font,cmap=symbols[sty.font,sty.bold];r,g,b=sty.rgb
        skew='.25' if sty.italic else '0'
        if len(ch)>1:
            actual='FEFF'+ch.encode('utf-16-be').hex().upper()
            ops.append(f'/Span <</ActualText <{actual}>>> BDC')
        glyph=cmap[display(ch)]
        ops.append(f'{r:.4f} {g:.4f} {b:.4f} rg BT {font} {glyph_size(sty.em):.6f} Tf 1 0 {skew} -1 {x:.5f} {y:.5f} Tm <{glyph}> Tj ET')
        if len(ch)>1:ops.append('EMC')
    ops.append('Q');p[NameObject('/Contents')]=pdf_stream(writer,'\n'.join(ops).encode('ascii'))
    out=BytesIO();writer.write(out);require(out.tell()<=16*1024*1024)
    return out.getvalue()


def reflow(data,previous,changed,directory,exe=None):
    glyph_host=exe if exe is not None else menu_host_command()
    try:
        return _reflow(data,previous,changed,directory,glyph_host)
    except ValueError as layout_error:
        from .legacy_shaped_pdf import substitute
        try:return substitute(data,previous,changed,directory,glyph_host)
        except (ValueError,KeyError,TypeError,IndexError,StopIteration,AttributeError,OverflowError,
                OSError,subprocess.TimeoutExpired,struct.error):
            raise layout_error


def _reflow(data,previous,changed,directory,exe):
    try:
        require(previous['canvas']==changed['canvas'])
        source_rows,new_rows=rows(previous),rows(changed)
        parts=defaultdict(list)
        for paragraphs in (source_rows,new_rows):
            for level,mark,spans,_,_ in paragraphs:
                for span in [mark,*spans]:parts[span.style.font].append(span.text or ' ')
        canonical=any(any(0xc0<=ord(ch)<=0x24f or unicodedata.combining(ch) for ch in v) for values in parts.values() for v in values)
        if canonical:
            for paragraphs in (source_rows,new_rows):
                for _,marker,spans,_,_ in paragraphs:
                    # Match Chromium's auto-kerning at ordinary display sizes.
                    # Letter-spaced and small text need an independent proof.
                    require(all(s.style.em>=20 and s.style.tracking==0 for s in [marker,*spans]))
        faces=directwrite(parts,directory,exe,canonical)
        page,observed=read_page(data)
        canvas=previous['canvas']
        require(abs(float(page.mediabox.width)-canvas['width']*72/canvas['resolution'])<1
                and abs(float(page.mediabox.height)-canvas['height']*72/canvas['resolution'])<1)
        # The old renderer inherited a default font for its line strut. Its
        # metrics affect baselines even though it paints no glyphs. Prove the
        # local candidate against the embedded baseline of every source glyph.
        tables=sfnt_tables((ROOT/'native/fonts/NotoSansCJK.otf').read_bytes())
        ascent,descent=struct.unpack_from('>hh',tables[b'hhea'],4)
        strut={'ascent':ascent,'descent':-descent,'em':struct.unpack_from('>H',tables[b'head'],18)[0]}
        first=position(previous,source_rows,faces,strut)
        final=position(changed,new_rows,faces,strut)
        old_shape=previous['layer']['text']['textShape'][0]['char']['_value']
        require(changed['layer']['text']['textShape'][0]['char']['_value']==old_shape)
        if old_shape=='paint':
            # The published canvas shifts point text by the first run's actual
            # ascent and half-leading. Measure that translation from the embedded
            # source, then prove it holds for every glyph before carrying it over.
            anchor=source_rows[0][2][0].style
            require(anchor==new_rows[0][2][0].style and first and observed and final)
            shift=round((observed[0][5]-first[0][3])*64)/64
            require(-max(anchor.em*3,anchor.leading*2)<=shift<=0)
            def translate(items):
                return [(c,style,x,y+shift) for c,style,x,y in items]
            first=translate(first);final=translate(final)
        # A different font or a cluster absent from this embedded source may
        # use multiple glyphs. Keep those edits on the published renderer.
        known={(ch,style.font,style.bold,style.italic) for ch,style,_,_ in first if len(ch)>1}
        require(all(len(ch)==1 or (ch,style.font,style.bold,style.italic) in known for ch,style,_,_ in final))
        mapping=source_faces(first,observed,page,faces)
        require(all((style.font,style.bold) in mapping for _,style,_,_ in final))
        return write_page(page,final,faces,mapping)
    except (IndexError,KeyError,StopIteration,TypeError,OverflowError,AttributeError,struct.error,OSError,subprocess.TimeoutExpired) as exc:
        raise ValueError('中文混排需要沿用原渲染器') from exc
