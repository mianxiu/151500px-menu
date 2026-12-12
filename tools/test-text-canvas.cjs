const assert = require('node:assert/strict');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const vm = require('node:vm');

const root = path.resolve(__dirname, '../generator/text-canvas');
const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'ps-menu-canvas-'));
const token = 'a'.repeat(32);
let watch, scan;
const localFs = {
    ...fs,
    watch: (_, callback) => { watch = callback; },
    readFileSync: (file, ...args) => file === path.join(root, 'connection.json')
        ? JSON.stringify({folder, token}) : fs.readFileSync(file, ...args)
};
const plugin = {};
vm.runInNewContext(fs.readFileSync(path.join(root, 'main.js'), 'utf8'), {
    exports: plugin, __dirname: root, Buffer, process,
    setInterval: (callback, wait) => { assert.equal(wait,150);scan=callback;return {unref(){}}; },
    require: name => name === 'fs' ? localFs : require(name)
});
let composite = {width: 0, height: 0, bitsPerChannel: 0, bounds: {left: 0, top: 0, right: 0, bottom: 0}};
const target = {doc: 7, layer: 9};
let history=5,changeDuringRead=false,calls=0,treeReads=0,canvasWidth=4;
plugin.init({
    evaluateJSXString: async script => {
        ++calls;
        const geometry=fs.readFileSync(path.join(root,'text-geometry.jsx'),'utf8').trim();
        const code=script.replace(geometry, "sample()");
        const doc={id:7,activeLayer:{id:9},width:{as:()=>canvasWidth},height:{as:()=>3},mode:1,bitsPerChannel:8};
        return vm.runInNewContext(code,{
            app:{documents:[doc],activeDocument:doc},stringIDToTypeID:x=>x,
            ActionReference:class {putEnumerated(){}},executeActionGet:()=>({getInteger:()=>history}),
            DocumentMode:{RGB:1},BitsPerChannelType:{EIGHT:8},
            sample(){assert.equal(target.layer,9);return 'point|1|2|0|0|1|0|0|0';}
        });
    },
    getDocumentInfo: async () => {++treeReads;return {layers: [
        {id: 10, visible: true, type: 'layer', index: 2},
        {id: 9, visible: true, type: 'textLayer', index: 1}
    ]};},
    getPixmap: async () => {if(changeDuringRead)++history;return composite;}
});
const {session} = JSON.parse(fs.readFileSync(path.join(folder, 'ready.json'), 'utf8'));

async function request(id, notify=true, pixelFormat) {
    const name = `read-${id}.json`;
    fs.writeFileSync(path.join(folder, name), JSON.stringify({session, token, id, ...target,
        background: true, expires: Date.now() + 8000,
        ...(pixelFormat===undefined?{}:{pixel_format:pixelFormat})}));
    if(notify)watch('rename', name);else scan();
    await new Promise(setImmediate);
    return JSON.parse(fs.readFileSync(path.join(folder, `${id}.json`), 'utf8'));
}

(async () => {
    try {
        const emptyId = 'b'.repeat(32);
        const empty = await request(emptyId,true,'bgra');
        assert.equal(calls,2);
        assert.equal(empty.error, undefined);
        assert.equal(empty.text_frame.wrap, false);
        assert.equal(empty.pixel_format, undefined);
        assert.deepEqual(fs.readFileSync(path.join(folder, `${emptyId}.rgba`)), Buffer.alloc(4 * 3 * 4));

        composite = {width: 1, height: 1, bitsPerChannel: 8, bounds: {left: 2, top: 1, right: 3, bottom: 2},
            getPixel: () => ({r: 23, g: 42, b: 19, a: 207})};
        const croppedId = 'c'.repeat(32);
        const cropped = await request(croppedId,true,'bgra');
        assert.equal(cropped.error, undefined);
        assert.equal(cropped.pixel_format, undefined);
        const expected = Buffer.alloc(4 * 3 * 4);
        expected.set([23, 42, 19, 207], 4 * (4 + 2));
        assert.deepEqual(fs.readFileSync(path.join(folder, `${croppedId}.rgba`)), expected);

        const getPixel4 = () => { throw Error('packed pixels should be read directly'); };
        composite = {...composite, channelCount: 4, bytesPerPixel: 4, rowBytes: 4, pixels: Buffer.from([207, 23, 42, 19]),
            getPixel4, getPixel: getPixel4};
        const packedId = 'e'.repeat(32);
        assert.equal((await request(packedId,false)).error, undefined);
        assert.deepEqual(fs.readFileSync(path.join(folder, packedId + '.rgba')), expected);

        const packedCrop = Buffer.from([
            207,23,42,19, 0,1,2,3, 127,190,8,99, 66,4,60,220
        ]);
        const bgraCrop = 'f'.repeat(32);
        composite = {...composite,width:2,height:2,rowBytes:8,pixels:packedCrop,
            bounds:{left:1,top:1,right:3,bottom:3}};
        const croppedReply = await request(bgraCrop,true,'bgra');
        assert.equal(croppedReply.error, undefined);
        assert.equal(croppedReply.pixel_format, 'bgra');
        assert.equal(typeof croppedReply.trace.pack_ms, 'number');
        assert.equal(fs.existsSync(path.join(folder, bgraCrop + '.rgba')), false);
        const bgraExpected = Buffer.alloc(4*3*4);
        bgraExpected.set([19,42,23,207, 3,2,1,0],20);
        bgraExpected.set([99,8,190,127, 220,60,4,66],36);
        assert.deepEqual(fs.readFileSync(path.join(folder,bgraCrop+'.bgra')), bgraExpected);
        assert.deepEqual(packedCrop, Buffer.from([
            207,23,42,19, 0,1,2,3, 127,190,8,99, 66,4,60,220
        ]));

        const fullRowId = '1'.repeat(32);
        composite = {...composite,width:4,height:1,rowBytes:16,pixels:packedCrop,
            bounds:{left:0,top:1,right:4,bottom:2}};
        const fullRow = await request(fullRowId,true,'bgra');
        assert.equal(fullRow.pixel_format, 'bgra');
        const rowExpected = Buffer.alloc(4*3*4);
        rowExpected.set([19,42,23,207, 3,2,1,0, 99,8,190,127, 220,60,4,66],16);
        assert.deepEqual(fs.readFileSync(path.join(folder,fullRowId+'.bgra')), rowExpected);

        target.layer=11;
        const trees=treeReads;
        assert.equal((await request('4'.repeat(32))).error_code,'target');
        assert.equal(treeReads,trees);
        target.layer=9;
        changeDuringRead=true;
        const staleId='5'.repeat(32);
        assert.equal((await request(staleId,true,'bgra')).error_code,'target');
        assert.equal(fs.existsSync(path.join(folder,staleId+'.bgra')),false);
        changeDuringRead=false;

        canvasWidth=8;
        const wideId='6'.repeat(32);
        const wide=Buffer.from(Array.from({length:56},(_,i)=>i));
        composite={...composite,width:7,height:2,rowBytes:28,pixels:wide,
            bounds:{left:1,top:1,right:8,bottom:3}};
        assert.equal((await request(wideId,true,'bgra')).pixel_format,'bgra');
        const padded=Buffer.alloc(8*3*4);
        for(let i=0;i<14;i++){
            const offset=(9+i+Math.floor(i/7))*4;
            padded.set([4*i+3,4*i+2,4*i+1,4*i],offset);
        }
        assert.deepEqual(fs.readFileSync(path.join(folder,wideId+'.bgra')),padded);
        canvasWidth=4;

        const badStrideId = '2'.repeat(32);
        const paddedPixel = () => ({r:23,g:42,b:19});
        composite = {...composite,width:1,height:1,rowBytes:8,pixels:Buffer.alloc(8),
            getPixel:paddedPixel,getPixel4:paddedPixel,bounds:{left:2,top:1,right:3,bottom:2}};
        const badStride = await request(badStrideId,true,'bgra');
        assert.equal(badStride.error, undefined);
        assert.equal(badStride.pixel_format, undefined);
        const strideExpected = Buffer.alloc(4*3*4);
        strideExpected.set([23,42,19,255],24);
        assert.deepEqual(fs.readFileSync(path.join(folder,badStrideId+'.rgba')), strideExpected);

        const badFormatId = '3'.repeat(32);
        assert.match((await request(badFormatId,true,'argb')).error, /画布像素格式无效/);
        assert.equal(fs.existsSync(path.join(folder,badFormatId+'.rgba')),false);
        assert.equal(fs.existsSync(path.join(folder,badFormatId+'.bgra')),false);

        composite = {width: 1, height: 1, bitsPerChannel: 0};
        assert.match((await request('d'.repeat(32))).error, /画布边界属性无效/);
        console.log('Legacy RGBA, negotiated BGRA, transparent crops, and invalid pixel/layout guards passed.');
    } finally {
        for (const name of fs.readdirSync(folder)) fs.unlinkSync(path.join(folder, name));
        fs.rmdirSync(folder);
    }
})().catch(error => { console.error(error); process.exitCode = 1; });
