// DOM unit test only. npm install --prefix build/ui-check --ignore-scripts linkedom@0.18.12
import {parseHTML} from '../build/ui-check/node_modules/linkedom/esm/index.js'
import {readFileSync} from 'node:fs'
import assert from 'node:assert/strict'
import analyze from '../web/analysis.js'
const {window,document}=parseHTML(readFileSync('web/studio.html','utf8'))
let resize
const viewport={matches:true,addEventListener:(_,fn)=>resize=fn}
Object.assign(globalThis,{window,document,matchMedia:()=>viewport,requestAnimationFrame:()=>0})
const select=window.HTMLSelectElement.prototype
const get=Object.getOwnPropertyDescriptor(select,'value').get
Object.defineProperty(select,'value',{get,set(v){for(const o of this.options)o.selected=o.value===v}})
const preferences=new Map()
globalThis.localStorage={getItem:k=>preferences.get(k),setItem:(k,v)=>preferences.set(k,v)}
const source=readFileSync('web/studio.js','utf8').replaceAll("from '/","from '"+new URL('../web/',import.meta.url).href)
const script=source+'\nexport {decks,graph};export function attach(context){ctx=context;master=ctx.createGain()}'
const {decks,graph,attach}=await import('data:text/javascript;base64,'+Buffer.from(script).toString('base64'))
const q=s=>document.querySelector(s)
assert.equal(decks.length,4)
assert.equal(document.querySelectorAll('.jog img').length,4)
q('#signature').click()
assert.equal(q('#disc-prefs').hidden,false)
const intensity=q('[data-disc=led]')
intensity.value='61';intensity.oninput()
assert.equal(JSON.parse(preferences.get('djfila.discs')).led,'61')
for(const [width,height] of [[640,320],[852,393],[790,380]]){
 window.innerWidth=width;window.innerHeight=height;resize()
 assert.ok(document.body.classList.contains('live-show'))
 assert.equal(document.querySelectorAll('.console .pads button').length,16)
 assert.equal(q('#mix-dock').parentNode,document.body)
 q('#live-hub').click();assert.ok(document.body.classList.contains('hub-open'))
 q('#live-hub').click();q('#live-switch').click()
 assert.ok(!document.body.classList.contains('live-show'))
 q('#live-switch').click()
}
assert.equal(q('#slot-a').hidden,false)
assert.equal(q('#slot-b').hidden,false)
window.innerWidth=390;window.innerHeight=780;resize()
assert.ok(document.body.classList.contains('live-portrait'))
assert.equal(q('#slot-b').hidden,false)
q('#live-switch').click()
assert.equal(q('#slot-b').hidden,true)
assert.ok(!document.body.classList.contains('live-portrait'))
console.log('PASS Signature center artwork, preferences, landscape and portrait dual performance + studio focus fallback')
assert.equal(q('#mix-dock').parentNode,document.body)
q('#mode').click()
q('#deck-nav').children[3].click()
assert.equal(document.body.dataset.pair,'cd')
assert.equal(q('#slot-d').hidden,false)
q('#lock-ui').click()
assert.equal(q('#mix-dock').inert,true)
q('#lock-ui').click()
viewport.matches=false;window.innerWidth=1366;window.innerHeight=768;resize()
assert(q('.console .mixer #mix-dock'))
assert.equal(q('#slot-a').hidden,false)
assert.equal(q('#slot-d').hidden,false)
const param=()=>({value:0,setTargetAtTime(v){this.value=v}})
const make=()=>({gain:param(),frequency:param(),Q:param(),delayTime:param(),connect(node){return node}})
attach({sampleRate:48000,currentTime:0,createGain:make,createBiquadFilter:make,createDelay:make,createAnalyser:make})
for(const d of decks){
 graph(d)
 Object.assign(d,analyze([new Float32Array(48000)],48000))
 for(const k of ['low','mid','high']){
  const ctrl=q('[data-ch="'+d.id+'"] [data-mx="'+k+'"]')
  ctrl.value='-6';ctrl.oninput()
  assert.equal(d.eq[k].gain.value,-6)
 }
}
q('#mode').click()
assert.equal(q('#extra-decks').hidden,true)
assert.equal(document.body.dataset.pair,'ab')
console.log('PASS mobile and desktop docking, deck selection, lock and EQ after analysis on A–D')
