import assert from 'node:assert/strict'
import {readFileSync} from 'node:fs'
import {createCore} from '../core.mjs'
const moduleUrl=new URL('../../../build-core-wasm/os-lto/ooidget-core.js',import.meta.url).href
const wasmBinary=readFileSync(new URL('../../../build-core-wasm/os-lto/ooidget-core.wasm',import.meta.url))
const core=await createCore({moduleUrl,wasmBinary,measure:false})
const widget={size:[60,60],state:{value:.5,disabled:0},focusable:true,
 interaction:`({drag(s,dx,dy){return {value:s.value-dy*.01}},context(){return {$cmd:'context'}},key(){}})`,
 layers:[{name:'entry',when:'ui.editing',text:"String(s.value*100-50)",frame:{l:0,t:0,w:60,h:20},input:{text:true,activate:'doubleClick',selectAll:true,value:"String(s.value*100-50)",commit:"Number.isFinite(Number(v))?{value:(Number(v)+50)/100}:{}"}}]}
const w=core.widget({root:'root',components:{root:{widget}}})
let t=1000;const frame=()=>w.frame(60,60,{zoom:1}),click=()=>{w.pointerDown(30,30,t++);w.pointerUp(30,30,t++);frame()}
try{
 frame();click();assert.equal(w.editing(),false,'Single click keeps knob behavior')
 w.pointerDown(30,30,t++);w.pointerMove(30,20,t++);w.pointerUp(30,20,t++);frame();assert.equal(w.editing(),false);assert(Math.abs(w.state().value-.6)<1e-6,JSON.stringify(w.state()))
 t+=500;click();click();assert(w.editing(),'Double click starts entry');w.character(51,t++);w.character(53,t++);w.key(13,{},t++);frame();assert.equal(w.state().value,.85)
 t+=500;click();click();w.character(45,t++);w.character(50,t++);w.character(48,t++);w.key(27,{},t++);frame();assert.equal(w.state().value,.85,'Escape cancels')
 w.contextMenu(30,30,t++);assert.equal(w.commands().at(-1).method,'context','Inactive editor keeps component context action');assert(!w.editing())
 w.key(113,{},t++);assert(w.editing(),'F2 activates despite ordinary key handler');w.key(27,{},t++);frame()
 w.key(13,{},t++);assert(w.editing());w.patch({value:.3});frame();w.key(13,{},t++);frame();assert.equal(w.state().value,.3,'Unmodified editor does not overwrite an external change')
 w.patch({disabled:1});frame();w.key(13,{},t++);assert(!w.editing(),'Numeric disabled flag prevents activation')
 assert.equal(w.error(),'');console.log('double-click input: click/drag preserved, numeric commit, Escape, F2, context, disabled passed')
}finally{w.destroy()}
