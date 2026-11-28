import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import {createCore} from '../core.mjs'
const moduleUrl=new URL('../../../build-core-wasm/os-lto/ooidget-core.js',import.meta.url).href
const wasmBinary=readFileSync(new URL('../../../build-core-wasm/os-lto/ooidget-core.wasm',import.meta.url))
const core=await createCore({moduleUrl,wasmBinary,measure:false})
const control={widget:{size:[80,40],focusable:true,interaction:`({click(){return {$cmd:'underlying'}},wheel(){return {$cmd:'wheel'}}})`}}
for(const overlay of [false,true]){
 const w=core.widget({root:'root',components:{root:{widget:{size:[80,40],children:[{use:'control',frame:[0,0,80,40]},{use:'shade',frame:[0,0,80,40]}]}},control,shade:{widget:{size:[80,40],pointerEvents:'none',children:[{use:'blocked',overlay,modal:overlay,frame:[0,0,80,40]}],layers:[{shape:'rect',frame:{l:0,t:0,r:0,b:0},effects:[{type:'fill',color:'#222222'}]}]}},blocked:{widget:{size:[80,40],interaction:`({click(){return {$cmd:'blocked'}}})`}}}})
 try{
  w.frame(80,40)
  w.pointerDown(20,20,1);w.pointerUp(20,20,2)
  assert.equal(w.commands().at(-1).method,'underlying','Excluded ancestor passes through even overlay descendants')
  assert.equal(w.hit(20,20),'1/0','Visual authoring hit still selects decoration descendant')
  w.wheel(20,20,1,3)
  assert.equal(w.commands().at(-1).method,'wheel','Wheel reaches underlying control')
  assert.equal(w.error(),'')
 }finally{w.destroy()}
}
console.log('pointerEvents none: ordinary/overlay subtrees pass pointer input through')
for(const override of ['auto',undefined]){
 const entry={use:'shade',frame:[0,0,80,40],...(override?{pointerEvents:override}:{})}
 const w=core.widget({root:'root',components:{root:{widget:{size:[80,40],children:[{use:'control',frame:[0,0,80,40]},entry]}},control,shade:{widget:{size:[80,40],pointerEvents:'none',interaction:`({click(){return {$cmd:'shade'}}})`}}}})
 try{w.frame(80,40);w.pointerDown(10,10,1);w.pointerUp(10,10,2);assert.equal(w.commands().at(-1).method,override?'shade':'underlying');assert.equal(w.error(),'')}finally{w.destroy()}
}
console.log('pointerEvents entry override takes precedence over component definition')
