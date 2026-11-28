// Browser SVG rendering through the shipped WASM mount, including retained views.
import assert from 'node:assert/strict'
import { serve, startChrome } from './helpers.mjs'

const site = await serve()
let chrome
try {
  chrome = await startChrome()
  await chrome.open(`${site.url}/core-wasm/tests/page.html?variant=os-lto`)
  const results = await chrome.evaluate(`(async () => {
    const literal = { size:[100,80], children:[{use:'control',props:{parameter:'payload'},bindRoot:{data:'payload'},frame:{l:0,t:0,w:80,h:60}}] }
    const dynamic = structuredClone(literal)
    dynamic.children[0].bindRoot.data = {keyExpr:'s.parameter'}
    await show({runtime:'wasm',name:'root',w:240,h:100,bundle:{components:{
      root:{widget:{size:[240,100],state:{show:true,unrelated:0},children:[
        {use:'literal',when:'s.show',frame:{l:0,t:0,w:100,h:80}},
        {use:'dynamic',when:'s.show',frame:{l:120,t:0,w:100,h:80}}
      ]}},literal:{widget:literal},dynamic:{widget:dynamic},
      control:{widget:{size:[80,60],state:{data:'fallback',tag:'linked'},layers:[
        {text:"s.data===null?'null':(s.data.label||s.data)",size:10},
        {text:'JSON.stringify({editing:ui.editing,box:ui.rootBox,size:ui.rootSize})',size:.5,box:[0,30,80,20]}
      ]}}
    }}})
    const w=current(), out=[]
    const capture=async label=>{w.draw();await rafs(2);out.push({label,views:w.core.findAll('tag').map(x=>x.view.data),texts:[...document.querySelectorAll('#stage text')].map(x=>x.textContent)})}
    const payload={nested:Array(2048).fill(.25),label:'first'}
    w.core.patch({payload});await capture('initial');await capture('retained')
    payload.nested[19]=.7;payload.label='changed';w.core.patch({payload});await capture('nested')
    w.core.patch({unrelated:1});await capture('unrelated')
    w.core.patch({payload:null});await capture('null')
    w.core.reset();w.core.patch({replacement:true});await capture('deleted')
    w.core.patch({show:false});await capture('hidden')
    w.core.patch({payload:{nested:[9,8],label:'restored'}});await capture('hidden-change')
    w.core.patch({unrelated:2});await capture('hidden-gap')
    w.core.patch({show:true});await capture('shown')
    w.destroy();return out
  })()`)
  const expected = ['first','first','changed','changed','null','fallback',null,null,null,'restored']
  assert.equal(results.length, expected.length)
  for (const [i, result] of results.entries()) {
    if (expected[i] === null) { assert.deepEqual(result.views, [], result.label); assert.deepEqual(result.texts, [], result.label); continue }
    assert.equal(result.views.length, 2, result.label)
    for (const value of result.views) assert.equal(value === null ? 'null' : value.label || value, expected[i], result.label)
    if (i < 4) for (const value of result.views) {
      assert.equal(value.nested.length, 2048, result.label)
      assert.equal(value.nested[19], i < 2 ? .25 : .7, result.label)
    }
    if (i === 9) for (const value of result.views) assert.deepEqual(value.nested, [9,8], result.label)
    assert.equal(result.texts.filter(t => t === expected[i]).length, 2, `${result.label}: rendered captions`)
    const contexts = result.texts.filter(t => t.startsWith('{')).map(JSON.parse)
    assert.deepEqual(contexts, [0,120].map(x => ({editing:false,box:{x,y:0,w:80,h:60},size:{w:240,h:100}})), `${result.label}: complete script geometry`)
  }
  assert.deepEqual(chrome.logs, [])
  console.log(JSON.stringify({passed:true,checkpoints:results.length,renderedCaptions:true,scriptGeometry:true}))
} finally { await chrome?.close(); await site.close() }
