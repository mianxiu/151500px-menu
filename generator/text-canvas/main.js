"use strict";

const fs = require("fs");
const path = require("path");
const crypto = require("crypto");
const idPattern = /^[a-f0-9]{32}$/;
const identityScript = "(function(){if(!app.documents.length)return '';var d=app.activeDocument,s=stringIDToTypeID,r=new ActionReference();r.putEnumerated(s('historyState'),s('ordinal'),s('targetEnum'));return [d.id,d.activeLayer.id,executeActionGet(r).getInteger(s('ID')),d.width.as('px'),d.height.as('px'),d.mode===DocumentMode.RGB&&d.bitsPerChannel===BitsPerChannelType.EIGHT?1:0].join('|');})()";
const textGeometryScript = fs.readFileSync(path.join(__dirname, "text-geometry.jsx"), "utf8");

// Read geometry in the same synchronous Photoshop call as the first identity.
// Only validated integers enter JSX. Non-target and oversized documents stop
// before the text descriptor read. The final identity check stays independent.
function backgroundScript(doc,layer) {
    if(!Number.isSafeInteger(doc) || !Number.isSafeInteger(layer))return identityScript;
    return `(function(){
        var key=${identityScript}, fields=key.split('|');
        if(+fields[0]!==${doc} || +fields[1]!==${layer} || fields[5]!=='1' ||
           !(fields[3]>0 && fields[4]>0 && fields[3]*fields[4]<=100000000))return key;
        return key+'#'+${textGeometryScript.trim()};
    })()`;
}

exports.init = function (generator) {
    let config;
    try {
        config = JSON.parse(fs.readFileSync(path.join(__dirname, "connection.json"), "utf8"));
        if (!config || !path.isAbsolute(config.folder) || !idPattern.test(config.token)) {
            console.error("151500px-menu-text-canvas: invalid connection.json");
            return;
        }
        fs.mkdirSync(config.folder, {recursive: true});
    } catch (error) {
        console.error("151500px-menu-text-canvas: init skipped:", error && error.message || error);
        return;
    }
    const session = crypto.randomBytes(16).toString("hex");
    function publish(name, data) {
        const file = path.join(config.folder, name);
        const tmp = file + "." + session + ".tmp";
        fs.writeFileSync(tmp, data);
        fs.renameSync(tmp, file);
    }
    const ready = {session, token:config.token, pid:process.pid, photoshopPid:process.ppid, version:4};
    try {
        publish("ready.json", JSON.stringify(ready));
    } catch (error) {
        console.error("151500px-menu-text-canvas: publish ready.json failed:", error && error.message || error);
        return;
    }
    let active = false;
    const seen = new Map();
    async function read(name) {
        if (!/^read-[a-f0-9]{32}\.json$/.test(name)) return;
        const id = name.slice(5,-5);
        const started=process.hrtime();
        const elapsed=()=>{const [sec,nano]=process.hrtime(started);return Math.round(sec*1000+nano/1e6);};
        const trace={};
        let accepted = false, ownsRead = false;
        const result = {session,id,trace};
        try {
            const req = JSON.parse(fs.readFileSync(path.join(config.folder,name),"utf8"));
            const now=Date.now();
            if (req.session !== session || req.token !== config.token || req.id !== id || !(now <= req.expires && req.expires <= now+15000)) return;
            for(const [key,expires] of seen)if(expires<now)seen.delete(key);
            if(seen.has(id))return;
            seen.set(id,req.expires);accepted=true;
            if(req.pixel_format!==undefined && req.pixel_format!=="bgra" && req.pixel_format!=="rgba")
                throw Error("画布像素格式无效");
            if(active)throw Error("上一项背景读取仍在执行，请稍后重试背景");
            active=ownsRead=true;
            const background=req.background===true;
            const script=background?backgroundScript(req.doc,req.layer):identityScript;
            const [before,frame=""]=String(await generator.evaluateJSXString(script,true)).split("#");
            const [doc,layer,history,width,height,rgb] = before.split("|").map(Number);
            trace.identity_ms=elapsed();
            if (doc !== req.doc || layer !== req.layer || !Number.isSafeInteger(history)){
                result.error_code="target";throw Error("背景读取目标已改变");
            }
            Object.assign(result,{doc,layer,history});
            Object.assign(trace,{source_width:width,source_height:height});
            if(!rgb || !Number.isFinite(width) || !Number.isFinite(height) || width<=0 || height<=0 || width*height>100000000){
                result.error_code="limited";
                throw Error(!rgb?"背景取图仅支持 RGB 8 位文档":"背景取图最多支持 1 亿像素的源画布");
            }
            const maxDimension=background?2048:640;
            const scale = Math.min(1,maxDimension/Math.max(width,height));
            const outW=Math.max(1,Math.round(width*scale)),outH=Math.max(1,Math.round(height*scale));
            const settings={inputRect:{left:0,top:0,right:width,bottom:height},outputRect:{left:0,top:0,right:outW,bottom:outH},clipToDocumentBounds:true,useICCProfile:"sRGB IEC61966-2.1",maxDimension};
            let pix=null,box=null,textFrame=null;
            if(background){
                const treeStarted=elapsed();
                const tree=await generator.getDocumentInfo(doc,{compInfo:false,imageInfo:false,layerInfo:true,expandSmartObjects:false,getTextStyles:false,getFullTextStyles:false,selectedLayers:false,getCompLayerSettings:true,getDefaultLayerFX:false});
                let selected=null,remaining=false,count=0;
                const hidden=[];
                function visit(rows,invisible){
                    for(const item of rows){
                        ++count;
                        const excluded=item.id===layer;
                        if(excluded)selected=item;
                        const hide=invisible || !item.visible || excluded;
                        if(hide)hidden.push(item.index);
                        if(item.type==="layerSection" && item.layers)visit(item.layers,hide);
                        else if(!hide)remaining=true;
                    }
                }
                visit(tree.layers,false);
                trace.tree_ms=elapsed()-treeStarted;trace.layers=count;
                if(!selected || !Number.isInteger(selected.index) || selected.type==="layerSection") throw Error("无法识别要排除的文字图层");
                const b=selected.bounds;
                if(b && [b.left,b.top,b.right,b.bottom].every(Number.isFinite))
                    box=[b.left/width,b.top/height,b.right/width,b.bottom/height];
                if(selected.type==="textLayer"){
                    const geometry=frame.split("|");
                    const [x,y,w,h,em,r,g,blue]=geometry.slice(1).map(Number);
                    if(geometry.length===9&&[x,y,w,h,em,r,g,blue].every(Number.isFinite)&&em>0){
                        if(geometry[0]==="box" && w>0 && h>0)
                            textFrame={box:[x/width,y/height,(x+w)/width,(y+h)/height],wrap:true};
                        else if(geometry[0]==="point")
                            textFrame={box:[x/width,(y-em)/height,(Math.max(x,width)+em)/width,Math.max(y+em,height)/height],wrap:false};
                        if(textFrame)Object.assign(textFrame,{em:em/height,color:[r,g,blue].map(v=>Math.max(0,Math.min(255,Math.round(v))))});
                    }
                }
                const pixelsStarted=elapsed();
                if(remaining)pix=await generator.getPixmap(doc,{firstLayerIndex:0,lastLayerIndex:tree.layers[0].index,hidden},settings);
                trace.pixels_ms=elapsed()-pixelsStarted;
            }else{
                const pixelsStarted=elapsed();
                pix=await generator.getDocumentPixmap(doc,settings);
                trace.pixels_ms=elapsed()-pixelsStarted;
            }
            if (String(await generator.evaluateJSXString(identityScript,true))!==before){
                result.error_code="target";throw Error("取图期间画布已改变");
            }
            if(Date.now()>req.expires)throw Error("背景读取已过期，请重试背景");
            const publishStarted=elapsed();
            const pixels=Buffer.alloc(outW*outH*4);
            let format="rgba";
            // Photoshop returns a zero-size pixmap with no usable sample
            // format when the visible composite is fully transparent.
            if(pix && !(pix.width===0 && pix.height===0)){
                const bounds=pix.bounds;
                if (!bounds || pix.bitsPerChannel!==8 || ![bounds.left,bounds.top,bounds.right,bounds.bottom].every(Number.isFinite))throw Error("画布边界属性无效");
                // Photoshop crops the pixmap to visible pixels on a transparent canvas.
                const originX=bounds.left,originY=bounds.top;
                if (!Number.isInteger(originX)||!Number.isInteger(originY)||bounds.right-originX!==pix.width||bounds.bottom-originY!==pix.height||
                    originX<0||originY<0||bounds.right>outW||bounds.bottom>outH)throw Error("画布位置与像素范围不一致 "+JSON.stringify([bounds,pix.width,pix.height,outW,outH]));
                // Use Adobe's packed 8-bit ARGB accessor only for its exact layout.
                const packed=Buffer.isBuffer(pix.pixels) && pix.channelCount===4 && pix.bytesPerPixel===4 &&
                    pix.rowBytes===pix.width*4 && pix.pixels.length===pix.width*pix.height*4 &&
                    typeof pix.getPixel4==="function" && pix.getPixel===pix.getPixel4;
                if(packed && pix.width>0 && pix.height>0 && req.pixel_format==="bgra"){
                    // Reversing four packed ARGB bytes produces BGRA without modifying Photoshop's buffer.
                    const rowBytes=pix.width*4;
                    if(pix.width===outW){
                        const start=originY*rowBytes;
                        pix.pixels.copy(pixels,start);
                        pixels.subarray(start,start+pix.pixels.length).swap32();
                    }else{
                        const batch=pix.width>=outW*.875;
                        for(let y=0;y<pix.height;y++){
                            const dest=((originY+y)*outW+originX)*4,src=y*rowBytes;
                            pix.pixels.copy(pixels,dest,src,src+rowBytes);
                            if(!batch)pixels.subarray(dest,dest+rowBytes).swap32();
                        }
                        // Transparent padding consists entirely of zero bytes.
                        // Batch adjacent rows when the crop fills most of the width.
                        if(batch)pixels.subarray(originY*outW*4,(originY+pix.height)*outW*4).swap32();
                    }
                    format="bgra";
                }else{
                    for(let y=0;y<pix.height;y++){
                        let dest=((originY+y)*outW+originX)*4;
                        for(let x=0,index=y*pix.width;x<pix.width;x++,index++,dest+=4){
                            if(packed){
                                const src=index*4;
                                pixels[dest]=pix.pixels[src+1];pixels[dest+1]=pix.pixels[src+2];
                                pixels[dest+2]=pix.pixels[src+3];pixels[dest+3]=pix.pixels[src];
                            }else{
                                const pixel=pix.getPixel(index);
                                pixels[dest]=pixel.r;pixels[dest+1]=pixel.g;
                                pixels[dest+2]=pixel.b;pixels[dest+3]=pixel.a===undefined?255:pixel.a;
                            }
                        }
                    }
                }
            }
            trace.pack_ms=elapsed()-publishStarted;
            publish(id+"."+format,pixels);
            if(format==="bgra")result.pixel_format=format;
            trace.publish_ms=elapsed()-publishStarted;
            Object.assign(result,{width:outW,height:outH,background,box,text_frame:textFrame});
        } catch(e) { result.error=String(e); }
        finally {
            if(ownsRead)active=false;
            if(accepted){
                trace.total_ms=elapsed();
                try{publish(id+".json",JSON.stringify(result));}catch(err){console.error("Canvas receipt publish failed",err && err.code || err);}
            }
        }
    }
    try {
        const watcher=fs.watch(config.folder,(event,name)=>{if(typeof name==="string")read(name);});
        watcher.on("error",(err)=>{console.error("Canvas watcher error",err && err.code || err);});
    } catch (error) {
        console.error("Canvas watcher unavailable",error && error.code || error);
    }
    const scan=setInterval(()=>{
        if(active)return;
        try {
            for(const name of fs.readdirSync(config.folder)) {
                if(/^read-[a-f0-9]{32}\.json$/.test(name)&&!seen.has(name.slice(5,-5)))read(name);
            }
        } catch(error) {
            if(error.code!=="ENOENT")console.error("Canvas request scan failed",error.code);
        }
    },150);
    scan.unref();
};
