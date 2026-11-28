import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {createCore} from '../core.mjs';
const core=await createCore({moduleUrl:new URL('../../../build-core-wasm/os-lto/ooidget-core.js',import.meta.url).href,wasmBinary:readFileSync(new URL('../../../build-core-wasm/os-lto/ooidget-core.wasm',import.meta.url)),measure:false});
const bundle={root:'root',components:{root:{widget:{size:[100,60],state:{clicks:0},interaction:'({click(s){return {clicks:s.clicks+1}}})'}}}};
const w=core.widget(bundle);
try{
 assert.equal(w.pointerMove(10,10,1),false,'No input target before first layout');
 assert.equal(w.contextMenu(10,10,2),false);assert.equal(w.wheel(10,10,1,3),false);assert.equal(w.pointerDown(10,10,4),false);w.pointerUp(10,10,5);
 w.frame(100,60,{zoom:1});w.pointerDown(10,10,10);w.pointerUp(10,10,11);assert.equal(w.state().clicks,1);
 w.load(bundle);assert.equal(w.pointerMove(10,10,20),false,'A replaced definition has no stale input tree');assert.equal(w.contextMenu(10,10,21),false);
 w.frame(100,60,{zoom:1});assert.equal(w.error(),'');console.log('input before first layout and after project replacement is safely ignored');
}finally{w.destroy()}
