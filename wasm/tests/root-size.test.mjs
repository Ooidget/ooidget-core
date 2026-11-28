import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {createCore} from '../core.mjs';
const core=await createCore({moduleUrl:new URL('../../../build-core-wasm/os-lto/ooidget-core.js',import.meta.url).href,wasmBinary:readFileSync(new URL('../../../build-core-wasm/os-lto/ooidget-core.wasm',import.meta.url)),measure:false});
const root={widget:{size:[200,120],children:[{use:'child',frame:{l:30,t:20,w:80,h:40}}]}};
const child={widget:{size:[40,20],interaction:'({press(s,ui){return {$cmd:"geometry",$args:{size:ui.rootSize,box:ui.rootBox,local:[ui.w,ui.h]}}}})',layers:[{text:'String(ui.rootSize.w)+"x"+String(ui.rootSize.h)',frame:{l:0,t:0,r:0,b:0},size:10,color:'#ffffff'}]}};
const w=core.widget({root:'root',components:{root,child}},{fit:true});
try{
 for(const [width,height,zoom] of [[200,120,0],[250,150,0],[400,240,2]]){
  const scale=zoom||1;
  const list=w.list(width,height,{zoom,device:1.25});
  assert(JSON.stringify(list).includes(`${width/scale}x${height/scale}`),'Root-size expressions refresh when the root resizes');
  w.pointerDown(40*scale,30*scale,1000);w.pointerUp(40*scale,30*scale,1001);
  const geometry=w.commands().filter(c=>c.method==='geometry').at(-1).params;
  assert.deepEqual(geometry.size,{w:width/scale,h:height/scale});
  assert.deepEqual(geometry.box,{x:30,y:20,w:80,h:40});assert.deepEqual(geometry.local,[80,40]);
 }
 assert.equal(w.error(),'');console.log('rootSize: root resize invalidation, nested boxes, zoom and device scale passed');
}finally{w.destroy()}
