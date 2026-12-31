import {createLocalLibrary,trackKey,filterTracks} from '/library.js'
import {SFX_PADS,triggerSfx} from '/sfx.js'
import {isHarmonicMatch} from '/analysis.js'
import {createMidiController} from '/midi.js'
import {performanceViewport} from '/screen.js'

const $=s=>document.querySelector(s)
function notice(t){
 const el=$('#notice')
 el.textContent=t
 el.classList.add('announcing')
 clearTimeout(notice.timer)
 notice.timer=setTimeout(()=>el.classList.remove('announcing'),3600)
}
const prefs={}
try{Object.assign(prefs,JSON.parse(localStorage.getItem('djfila.discs')||'{}'))}catch{}
function styleDiscs(save=false){
 const b=document.body
 b.dataset.finish=prefs.finish
 b.classList.toggle('smooth-face',!prefs.grooves)
 b.classList.toggle('no-needle',!prefs.marker)
 b.style.setProperty('--depth',prefs.depth+'px')
 b.style.setProperty('--led',prefs.led/100)
 decks.forEach((d,i)=>{
  const letter='abcd'[i]
  d.el.style.setProperty('--c',prefs[letter])
  b.style.setProperty('--deck-'+letter,prefs[letter])
  d.el.querySelector('.jog img').src=prefs.art||'/assets/Phantom_Emblem.svg'
 })
 if(save)try{localStorage.setItem('djfila.discs',JSON.stringify(prefs))}catch{notice('Local preferences could not be saved.')}
}
function setupDiscs(){
 $('#signature').onclick=()=>{
  const box=$('#disc-prefs');box.hidden=!box.hidden
  $('#signature').setAttribute('aria-expanded',String(!box.hidden))
 }
 $('#vibration').hidden=!navigator.vibrate
 for(const input of document.querySelectorAll('[data-disc]')){
  const k=input.dataset.disc,flag=input.type==='checkbox'
  if(k in prefs){if(flag)input.checked=prefs[k];else input.value=prefs[k]}
  const read=()=>{prefs[k]=flag?input.checked:(input.value||input.querySelector('option')?.value)}
  read()
  input.oninput=()=>{read();styleDiscs(true)}
 }
 $('#choose-art').onclick=()=>$('#upload-art').click()
 $('#upload-art').onchange=e=>{
  const f=e.target.files[0];if(!f)return
  if(f.size>1200000||!['image/png','image/jpeg','image/webp'].includes(f.type))return notice('Use PNG, JPEG or WebP under 1.2 MB.')
  const reader=new FileReader()
  reader.onload=()=>{prefs.art=reader.result;styleDiscs(true)}
  reader.readAsDataURL(f)
 }
 $('#reset-art').onclick=()=>{delete prefs.art;styleDiscs(true)}
 styleDiscs()
}
const THEMES={
 electric:{decks:['#20d8ff','#ff982e','#b08aff','#32e2a0'],low:'#00a8e8',mid:'#fd8b00',high:'#e1e2eb',playhead:'#ffffff'},
 acid:{decks:['#aff751','#ff67ad','#c180ff','#75b809'],low:'#aff751',mid:'#ff67ad',high:'#faf8fe',playhead:'#aff751'},
 daylight:{decks:['#1d4ed8','#fd651e','#006948','#2563eb'],low:'#1d4ed8',mid:'#fd651e',high:'#0b1c30',playhead:'#0b1c30'},
}
let activeTheme='electric'
let DECK_COLORS=THEMES.electric.decks
const PAD_COLORS=['#e53945','#fb8c00','#2962ff','#d81b60','#2eb85c','#00acc1','#ffb300','#8e24aa']
const DEFAULT_CUE_LABELS=['INTRO','BUILD','DROP','BREAK','OUTRO','CUE 6','CUE 7','CUE 8']
const PAD_FX_LABELS=['ECHO 1/2','ECHO 1','DUB 3/4','LP SWEEP','HP SWEEP','HALF SPD','BACK 2B','FX OFF']

function applyTheme(name){
 const key=Object.hasOwn(THEMES,name)?name:'electric'
 activeTheme=key
 DECK_COLORS=THEMES[key].decks
 document.body.dataset.theme=key
 const sel=$('#theme-select');if(sel)sel.value=key
 if(prefs.a)styleDiscs()
 try{localStorage.setItem('djfila.theme',key)}catch{}
 requestAnimationFrame(()=>{for(const d of decks)d.draw()})
}
const LOOP_BEATS=[0.25,0.5,1,2,4,8,16,32]
const JUMP_BEATS=[-16,-8,-4,-1,1,4,8,16]

let ctx,master,monitor,capture,ready,recorder,workletNode,clippedAt=0,limiterGr=0
let keylockReady=false,cueBus=null,cueRoute=null,splitCueOn=false,cueBlend=.25
let waveZoom=1,libFilter='all',libSort='updatedAt',libAsc=false,automixOn=false,automixBusy=false,fourMode=false,uiLocked=false,wakeLock=null
const decks=[]
const library=createLocalLibrary()
let libraryItems=[]

const fxState=[
 {target:0,type:'echo',div:1,wet:0,on:false,taps:[]},
 {target:1,type:'echo',div:0.5,wet:0,on:false,taps:[]},
]

if('serviceWorker' in navigator){
 navigator.serviceWorker.register('/sw.js',{scope:'/'}).catch(()=>{})
}

function updateOnlineBadge(){
 const p=$('#offline-pill');if(!p)return
 p.textContent=navigator.onLine?'Online':'Offline'
 p.classList.toggle('ok',navigator.onLine)
 p.classList.toggle('warn',!navigator.onLine)
}
window.addEventListener('online',updateOnlineBadge)
window.addEventListener('offline',updateOnlineBadge)
updateOnlineBadge()

function updateViewportBadge(){
 const b=$('#viewport-badge');if(!b)return
 const o=window.innerWidth>=window.innerHeight?'L':'P'
 b.textContent=`${window.innerWidth}×${window.innerHeight} ${o}`
}
window.addEventListener('resize',()=>{updateViewportBadge();requestAnimationFrame(()=>{for(const d of decks)d.draw()})})
window.addEventListener('orientationchange',()=>setTimeout(()=>{updateViewportBadge();for(const d of decks)d.draw()},120))
updateViewportBadge()

function crossfadeGain(x,curve,isRight){
 const t=isRight?x:1-x
 if(curve==='linear')return t
 if(curve==='sharp')return Math.min(1,t*2.4)
 return Math.sin(t*Math.PI/2)
}

function meter(node){
 const a=ctx.createAnalyser();a.fftSize=512;node.connect(a)
 const buf=new Float32Array(512)
 return ()=>{a.getFloatTimeDomainData(buf);let p=0;for(let i=0;i<512;i++)p=Math.max(p,Math.abs(buf[i]));return p}
}
function smooth(param,v){if(ctx&&param)param.setTargetAtTime(v,ctx.currentTime,.012)}

async function audio(){
 if(!ctx){
  ctx=new AudioContext()
  master=ctx.createGain();master.gain.value=(+$('#master').value)/100
  ready=(async()=>{
   let end=master
   try{
    await ctx.audioWorklet.addModule('/master.js')
    workletNode=new AudioWorkletNode(ctx,'fila-master',{outputChannelCount:[2]})
    workletNode.port.onmessage=e=>{
     if(e.data?.clipped)clippedAt=performance.now()
     if(typeof e.data?.gr==='number')limiterGr=e.data.gr
    }
    master.connect(workletNode);end=workletNode
   }catch{
    end=ctx.createDynamicsCompressor();end.threshold.value=-4;end.ratio.value=18;master.connect(end)
   }
   try{await ctx.audioWorklet.addModule('/keylock.js');keylockReady=true}catch{keylockReady=false}
   monitor=meter(end)
   // Recording taps the clean stereo master before any split-cue routing.
   if(ctx.createMediaStreamDestination){capture=ctx.createMediaStreamDestination();end.connect(capture)}
   if(ctx.createChannelMerger){
    const mono=()=>{const g=ctx.createGain();g.channelCount=1;g.channelCountMode='explicit';g.channelInterpretation='speakers';return g}
    const direct=ctx.createGain(),split=ctx.createGain(),masterMono=mono(),cueMono=mono()
    const rightCue=ctx.createGain(),rightMaster=ctx.createGain(),merger=ctx.createChannelMerger(2)
    cueBus=cueMono
    end.connect(direct).connect(ctx.destination)
    end.connect(masterMono)
    masterMono.connect(merger,0,0)
    masterMono.connect(rightMaster).connect(merger,0,1)
    cueMono.connect(rightCue).connect(merger,0,1)
    merger.connect(split).connect(ctx.destination)
    cueRoute={direct,split,rightCue,rightMaster}
    applyCueRoute()
   }else end.connect(ctx.destination)
   decks.forEach(d=>{if(d.cueTap&&cueBus)d.cueTap.connect(cueBus)})
  })()
 }
 await ctx.resume();await ready
}

// Mono split cue: left = master mono, right = PFL cue blended with master.
function applyCueRoute(){
 if(!cueRoute)return
 smooth(cueRoute.direct.gain,splitCueOn?0:1)
 smooth(cueRoute.split.gain,splitCueOn?1:0)
 smooth(cueRoute.rightCue.gain,1-cueBlend)
 smooth(cueRoute.rightMaster.gain,cueBlend)
}
function setSplitCue(on){
 splitCueOn=!!on
 const b=$('#split-cue');if(b){b.classList.toggle('active',splitCueOn);b.setAttribute('aria-pressed',String(splitCueOn))}
 const mixCtl=$('#cue-mix');if(mixCtl)mixCtl.disabled=!splitCueOn
 applyCueRoute()
 try{localStorage.setItem('djfila.splitcue',JSON.stringify({on:splitCueOn,blend:cueBlend}))}catch{}
}
function saveSessionSoon(){
 clearTimeout(saveSessionSoon._t)
 saveSessionSoon._t=setTimeout(()=>{
  library.saveSession({
   cross:+$('#cross').value,
   master:+$('#master').value,
   curve:$('#xfade-curve')?.value||'smooth',
   zoom:waveZoom,
   four:fourMode,
  }).catch(()=>{})
 },300)
}

function fade(){
 const x=+$('#cross').value/100
 const curve=$('#xfade-curve')?.value||'smooth'
 decks.forEach((d,i)=>{if(d.fader)smooth(d.fader.gain,crossfadeGain(x,curve,Boolean(i%2)))})
 saveSessionSoon()
}
$('#cross').oninput=()=>{if(automixOn)setAutomix(false);fade()}
$('#xfade-curve').onchange=fade
$('#center').onclick=()=>{$('#cross').value=50;$('#cross').oninput()}
$('#master').oninput=e=>{if(master)smooth(master.gain,+e.target.value/100);saveSessionSoon()}
try{const s=JSON.parse(localStorage.getItem('djfila.splitcue')||'null');if(s){cueBlend=Math.max(0,Math.min(1,+s.blend||0));splitCueOn=!!s.on}}catch{}
if($('#cue-mix')){
 $('#cue-mix').value=Math.round(cueBlend*100)
 $('#cue-mix').oninput=e=>{cueBlend=+e.target.value/100;setSplitCue(splitCueOn)}
}
if($('#split-cue'))$('#split-cue').onclick=()=>setSplitCue(!splitCueOn)
setSplitCue(splitCueOn)

/* Workspace Presets */
function setWorkspace(ws){
 document.body.classList.remove('ws-professional','ws-performance','ws-library')
 if(ws==='performance')document.body.classList.add('ws-performance')
 else if(ws==='library')document.body.classList.add('ws-library')
 else document.body.classList.add('ws-professional')
 document.querySelectorAll('[data-ws]').forEach(b=>b.classList.toggle('active',b.dataset.ws===ws))
 requestAnimationFrame(()=>{for(const d of decks)d.draw()})
}
document.querySelectorAll('[data-ws]').forEach(b=>b.onclick=()=>setWorkspace(b.dataset.ws))

const narrow=matchMedia('(max-width: 900px)')
const dock=$('#mix-dock'),home=dock.parentNode
let selected=0
let studioOverride=false
const liveSwitch=document.createElement('button'),hub=document.createElement('button')
liveSwitch.id='live-switch';hub.id='live-hub';hub.textContent='Mixer'
liveSwitch.type=hub.type='button'
hub.setAttribute('aria-expanded','false')
const liveBrand=document.createElement('div')
liveBrand.id='live-brand';liveBrand.textContent='PHANTOM'
document.body.append(liveSwitch,hub,liveBrand)
liveSwitch.onclick=()=>{studioOverride=!studioOverride;arrange()}
hub.onclick=()=>{const open=document.body.classList.toggle('hub-open');hub.setAttribute('aria-expanded',String(open));hub.textContent=open?'Close':'Mixer'}
window.addEventListener('resize',()=>arrange())
function arrange(){
 const viewport=performanceViewport(window.innerWidth,window.innerHeight,fourMode)
 const portrait=viewport==='portrait'
 const eligible=Boolean(viewport)
 const live=eligible&&!studioOverride
 document.body.classList.toggle('live-show',live)
 document.body.classList.toggle('live-portrait',live&&portrait)
 liveBrand.hidden=!live
 liveSwitch.hidden=!eligible;hub.hidden=!live;liveSwitch.textContent=live?'Studio':'Live'
 if(!live){document.body.classList.remove('hub-open');hub.setAttribute('aria-expanded','false');hub.textContent='Mixer'}
 if(live)$('#waves').hidden=false

 const mobile=!live&&narrow.matches&&!(window.innerWidth>=650&&window.innerHeight<window.innerWidth)
 if(live||narrow.matches)document.body.append(dock)
 else home.append(dock)
 if(!fourMode&&selected>1)selected=0
 document.body.dataset.pair=selected<2?'ab':'cd'
 document.querySelectorAll('#deck-nav button').forEach((button,i)=>{
  button.hidden=i>1&&!fourMode
  button.setAttribute('aria-pressed',String(i===selected))
  button.classList.toggle('active',i===selected)
 })
 for(const [i,letter] of [...'abcd'].entries()){
  $('#slot-'+letter).hidden=mobile&&selected!==i
 }
 document.querySelectorAll('.fx-assign button').forEach(b=>b.hidden=!fourMode&&+b.dataset.target>1)
 $('.xfade-top span:first-child').textContent=fourMode?'AC':'A'
 $('.xfade-top span:last-child').textContent=fourMode?'BD':'B'
 requestAnimationFrame(()=>decks.forEach(d=>d.draw()))
}
for(const [i,letter] of [...'ABCD'].entries()){
 const b=document.createElement('button')
 b.textContent='Deck '+letter
 b.onclick=()=>{selected=i;arrange()}
 $('#deck-nav').append(b)
}
narrow.addEventListener('change',arrange)
window.addEventListener('resize',arrange)
$('#mode').onclick=()=>{
 fourMode=!fourMode
 $('#extra-decks').hidden=!fourMode
 if(!fourMode)fxState.forEach((s,i)=>{if(s.target>1)document.querySelectorAll('.fx-bank')[i].querySelector('[data-target="'+i+'"]').click()})
 arrange();renderLibrary()
 $('#mode').textContent=fourMode?'2 Decks':'4 Decks'
 $('#mode').classList.toggle('active',fourMode)
 for(const d of decks.slice(2)){if(!fourMode)d.pause();d.wave.hidden=!fourMode}
 saveSessionSoon()
 requestAnimationFrame(()=>{for(const d of decks)d.draw()})
}

$('#fx-toggle').onclick=()=>{
 const open=$('#fx-rack').hidden
 $('#fx-rack').hidden=!open
 $('#fx-toggle').classList.toggle('active',open)
 $('#fx-toggle').setAttribute('aria-pressed',String(open))
}
$('#waves-toggle').onclick=()=>{
 const open=$('#waves').hidden
 $('#waves').hidden=!open
 $('#waves-toggle').classList.toggle('active',open)
 $('#waves-toggle').setAttribute('aria-pressed',String(open))
}
$('#zoom-in').onclick=()=>{waveZoom=Math.min(8,waveZoom*2);$('#zoom-val').textContent=waveZoom+'×';saveSessionSoon();for(const d of decks)d.draw()}
$('#zoom-out').onclick=()=>{waveZoom=Math.max(1,waveZoom/2);$('#zoom-val').textContent=waveZoom+'×';saveSessionSoon();for(const d of decks)d.draw()}
$('#lock-ui').onclick=()=>{
 uiLocked=!uiLocked
 $('#lock-ui').classList.toggle('active',uiLocked)
 $('#lock-ui').setAttribute('aria-pressed',String(uiLocked))
 $('#lock-ui').textContent=uiLocked?'Locked':'Lock'
 document.body.classList.toggle('ui-locked',uiLocked)
 $('.studio-main').inert=uiLocked
 dock.inert=uiLocked
 document.querySelectorAll('.topbar button:not(#lock-ui),.topbar select,.topbar a').forEach(el=>el.inert=uiLocked)
 notice(uiLocked?'Controls locked. Tap Locked to unlock.':'Controls unlocked.')
}
$('#full').hidden=!document.fullscreenEnabled
$('#full').onclick=()=>document.fullscreenElement?document.exitFullscreen():document.documentElement.requestFullscreen()
document.addEventListener('fullscreenchange',()=>$('#full').classList.toggle('active',Boolean(document.fullscreenElement)))

$('#awake').hidden=!('wakeLock' in navigator)
$('#awake').onclick=async()=>{
 if(wakeLock){await wakeLock.release();wakeLock=null;$('#awake').classList.remove('active');return}
 try{wakeLock=await navigator.wakeLock.request('screen');$('#awake').classList.add('active');notice('Screen wake lock active.')}
 catch{notice('Wake lock unavailable.')}
}

function setAutomix(on){
 automixOn=on
 $('#automix').classList.toggle('active',on)
 $('#automix').setAttribute('aria-pressed',String(on))
}
$('#automix').onclick=()=>{
 setAutomix(!automixOn)
 if(automixOn){
  if(!decks[0].buffer||!decks[1].buffer){setAutomix(false);return notice('Load tracks on Decks A and B for AutoMix.')}
  notice('AutoMix armed'+(isHarmonicMatch(decks[0].camelot,decks[1].camelot)?' · Harmonic match':''))
 }
}

/* FX1 / FX2 Bank Audio Routing */
function applyFx(bank){
 const state=fxState[bank]
 for(const d of decks){
  if(!d.effects)continue
  const fx=d.effects[bank],enabled=state.on&&state.target===d.id
  const amount=state.wet/100
  const period=state.tapSeconds||60/((d.bpm||120)*d.rate)
  smooth(fx.delay.delayTime,Math.min(1.95,Math.max(.04,period*state.div)))
  smooth(fx.feedback.gain,enabled&&state.type==='echo'?.4:0)
  smooth(fx.wet.gain,enabled&&['echo','delay'].includes(state.type)?amount*.75:0)
  const low=enabled&&state.type==='filter-lp',high=enabled&&state.type==='filter-hp'
  smooth(fx.lp.frequency,Math.min(21000,ctx.sampleRate*.49)*(low?Math.pow(.01,amount):1))
  smooth(fx.hp.frequency,high?12*Math.pow(400,amount):12)
 }
}
document.querySelectorAll('.fx-bank').forEach(el=>{
 const b=+el.dataset.bank,s=fxState[b]
 el.querySelectorAll('.fx-assign button').forEach(btn=>btn.onclick=()=>{
  s.target=+btn.dataset.target
  el.querySelectorAll('.fx-assign button').forEach(x=>x.classList.toggle('active',x===btn))
  s.tapSeconds=0
  applyFx(b)
 })
 el.querySelector('.fx-type').onchange=e=>{s.type=e.target.value;applyFx(b)}
 el.querySelector('.fx-div').onchange=e=>{s.div=+e.target.value;applyFx(b)}
 el.querySelector('.fx-wet').oninput=e=>{s.wet=+e.target.value;applyFx(b)}
 el.querySelector('.fx-on').onclick=e=>{
  s.on=!s.on;e.target.classList.toggle('active',s.on);e.target.setAttribute('aria-pressed',String(s.on));applyFx(b)
 }
 el.querySelector('.fx-tap').onclick=()=>{
  const now=performance.now()
  s.taps=s.taps.filter(t=>now-t<2500);s.taps.push(now)
  if(s.taps.length>=2){
   const avg=(s.taps[s.taps.length-1]-s.taps[0])/(s.taps.length-1)
   s.tapSeconds=avg/1000;applyFx(b)
   notice(`FX${b+1} tap: ${Math.round(60000/avg)} BPM`)
  }
 }
})

for(let i=2;i<4;i++){
 const col=$('.mx-ch').cloneNode(true),letter='ABCD'[i]
 col.dataset.ch=i
 col.querySelector('.mx-ch-lbl').textContent='CH '+letter
 col.querySelector('meter').id='meter-'+letter.toLowerCase()
 $('#cd-mixer').append(col)
}

document.querySelectorAll('.mx-ch').forEach(col=>{
 const i=+col.dataset.ch
 col.querySelectorAll('[data-mx]').forEach(ctrl=>{
  const k=ctrl.dataset.mx
  ctrl.setAttribute('aria-label','Deck '+'ABCD'[i]+' '+k)
  ctrl.ondblclick=()=>{ctrl.value=ctrl.defaultValue;ctrl.oninput()}
  {
   ctrl.oninput=()=>{
    ctrl.title=k+' '+ctrl.value
    const d=decks[i];if(!d||!d.vol)return
    const v=+ctrl.value
    if(k==='vol')smooth(d.vol.gain,v/100)
    else if(k==='gain')smooth(d.trim.gain,v/100)
    else if(k==='high'||k==='mid'||k==='low')smooth(d.eq[k].gain,v)
    else if(k==='flt'){
     smooth(d.hp.frequency,12*500**(Math.max(0,v)/100))
     smooth(d.lp.frequency,Math.min(21000,ctx.sampleRate*.49)*Math.pow(0.015,Math.max(0,-v)/100))
    }
   }
  }
 })
})

/* MIDI Controller */
const midi=createMidiController({
 onStatus:msg=>{if($('#midi-status'))$('#midi-status').textContent=msg;notice(msg)},
 onControl:(target,val)=>{
  if(target==='cross'){$('#cross').value=Math.round(val*100);$('#cross').oninput()}
  else if(target==='master'){$('#master').value=Math.round(val*100);$('#master').oninput({target:$('#master')})}
  else if(target==='playA'&&val>0.5)decks[0]?.togglePlay()
  else if(target==='playB'&&val>0.5)decks[1]?.togglePlay()
 },
})
$('#midi-btn').onclick=async()=>{
 await midi.connect()
 if(!Object.keys(midi.getMappings()).length){midi.map('b0:1:7','cross');midi.map('b0:1:10','master')}
}

/* Recording */
$('#record').hidden=!window.MediaRecorder
$('#record').onclick=async()=>{
 const button=$('#record')
 if(recorder?.state==='recording'){recorder.stop();return}
 try{
  await audio()
  const chunks=[],r=recorder=new MediaRecorder(capture.stream)
  let size=0
  r.ondataavailable=e=>{chunks.push(e.data);size+=e.data.size;if(size>128*1024*1024&&r.state==='recording')r.stop()}
  r.onstop=()=>{
   const link=document.createElement('a')
   link.href=URL.createObjectURL(new Blob(chunks,{type:r.mimeType}))
   link.download='PHANTOM-'+Date.now()+(r.mimeType.includes('mp4')?'.mp4':r.mimeType.includes('ogg')?'.ogg':'.webm')
   link.textContent='Save '+link.download;$('#takes').append(link)
   button.textContent='● Rec';button.classList.remove('active')
  }
  r.start(1000);button.textContent='■ Stop';button.classList.add('active')
 }catch(e){notice(e.message)}
}

/* Local Library Table */
function clock(s){
 const neg=s<0,abs=Math.abs(s||0)
 return (neg?'-':'')+Math.floor(abs/60).toString().padStart(2,'0')+':'+Math.floor(abs%60).toString().padStart(2,'0')
}
function updateStoragePill(){
 library.storageEstimate().then(est=>{
  if(!est||!$('#storage-pill'))return
  $('#storage-pill').textContent=`${((est.usage||0)/(1024*1024)).toFixed(1)} MB`
 }).catch(()=>{})
}
function renderLibrary(){
 const tbody=$('#lib-tbody');if(!tbody)return
 const rows=filterTracks(libraryItems,$('#lib-search').value,libFilter)
 rows.sort((a,b)=>{
  const av=a[libSort]??'',bv=b[libSort]??''
  if(typeof av==='number'&&typeof bv==='number')return libAsc?av-bv:bv-av
  return libAsc?String(av).localeCompare(String(bv)):String(bv).localeCompare(String(av))
 })
 $('#lib-count').textContent=`${rows.length} track${rows.length===1?'':'s'}`
 tbody.innerHTML=''
 if(!rows.length){
  tbody.innerHTML='<tr class="lib-empty-row"><td colspan="7">No tracks yet — import WAV/MP3 files on any deck to build your offline collection.</td></tr>'
  return
 }
 for(const item of rows){
  const tr=document.createElement('tr')
  const tdTitle=document.createElement('td');tdTitle.className='title-cell';tdTitle.textContent=(item.storedOffline?'● ':'')+item.name
  const tdBpm=document.createElement('td');tdBpm.textContent=item.bpm?item.bpm.toFixed(1):'—'
  const tdKey=document.createElement('td');tdKey.textContent=item.camelot?`${item.camelot} ${item.key}`:'—'
  const tdDur=document.createElement('td');tdDur.textContent=clock(item.duration||0)
  const tdCues=document.createElement('td');tdCues.textContent=String((item.cues||[]).filter(v=>v!=null).length)
  const tdLoad=document.createElement('td')
  if(item.storedOffline){
   for(let k=0;k<(fourMode?4:2);k++){
    const lb=document.createElement('button');lb.textContent='ABCD'[k]
    lb.onclick=async()=>{
     const f=await library.loadAudioCopy(item.id).catch(()=>null)
     if(f){
      selected=k;arrange();setWorkspace('professional')
      await decks[k].loadFile(f,item.id)
     }
     else notice('Offline copy missing — re-import original file.')
    }
    tdLoad.append(lb)
   }
  }else{
   const choose=document.createElement('button')
   choose.textContent='Locate'
   choose.title='Choose the original file to load on deck '+'ABCD'[selected]
   choose.onclick=()=>{
    const target=narrow.matches?selected:Math.max(0,decks.findIndex((d,i)=>!d.buffer&&i<(fourMode?4:2)))
    const input=document.createElement('input');input.type='file';input.accept='audio/*'
    input.onchange=async()=>{
     const f=input.files[0];if(!f)return
     if(f.name!==item.name||(item.size&&f.size!==item.size))return notice('Choose the original file: '+item.name)
     selected=target;arrange();setWorkspace('professional')
     await decks[target].loadFile(f)
    }
    input.click()
   }
   tdLoad.append(choose)
  }
  const tdAct=document.createElement('td')
  const fav=document.createElement('button');fav.textContent=item.favorite?'★':'☆'
  fav.setAttribute('aria-label',(item.favorite?'Unfavorite ':'Favorite ')+item.name)
  fav.onclick=async()=>{await library.toggleFavorite(item.id);libraryItems=await library.listTracks();renderLibrary()}
  const del=document.createElement('button');del.textContent='✕'
  del.setAttribute('aria-label','Remove '+item.name)
  del.onclick=async()=>{
   if(!window.confirm('Remove '+item.name+' from this library? Saved cues and offline copies may be lost. The original file stays on your device.'))return
   await library.deleteTrack(item.id);libraryItems=await library.listTracks();renderLibrary();updateStoragePill()}
  tdAct.append(fav,del)
  tr.append(tdTitle,tdBpm,tdKey,tdDur,tdCues,tdLoad,tdAct)
  tbody.append(tr)
 }
}
$('#lib-search').oninput=renderLibrary
document.querySelectorAll('.lib-nav button[data-filter]').forEach(b=>b.onclick=()=>{
 libFilter=b.dataset.filter
 document.querySelectorAll('.lib-nav button[data-filter]').forEach(x=>x.classList.toggle('active',x===b))
 renderLibrary()
})
document.querySelectorAll('.lib-table th[data-sort]').forEach(th=>th.onclick=()=>{
 const col=th.dataset.sort
 if(libSort===col)libAsc=!libAsc
 else{libSort=col;libAsc=col==='name'}
 renderLibrary()
})
library.listTracks().then(list=>{libraryItems=list;renderLibrary();updateStoragePill()}).catch(()=>{})

/* Offline SFX Sampler */
const sfxGrid=$('#sfx-grid')
function addSfxButton(label,onFire){
 const b=document.createElement('button');b.className='sfx-pad';b.textContent=label
 b.onclick=async()=>{
  try{await audio();onFire();b.classList.add('active');setTimeout(()=>b.classList.remove('active'),180)}
  catch(e){notice('SFX unavailable: '+e.message)}
 }
 sfxGrid.append(b)
}
for(const pad of SFX_PADS)addSfxButton(pad.label,()=>triggerSfx(ctx,master,pad.id))
$('#import-sample').onclick=()=>$('#sample-file').click()
$('#sample-file').onchange=async e=>{
 const f=e.target.files?.[0];e.target.value=''
 if(!f)return
 try{
  await audio()
  const buf=await ctx.decodeAudioData(await f.arrayBuffer())
  addSfxButton(f.name.slice(0,10),()=>{const s=ctx.createBufferSource();s.buffer=buf;s.connect(master);s.start()})
  notice('Loaded sample: '+f.name)
 }catch(err){notice('Sample failed: '+err.message)}
}

function hexRgb(hex){
 const n=parseInt(String(hex||'#ffffff').replace('#',''),16)
 return [(n>>16)&255,(n>>8)&255,n&255]
}
const themeRgbCache={}
function themeRgb(name){
 if(!themeRgbCache[name]){
  const p=THEMES[name]||THEMES.electric
  themeRgbCache[name]={low:hexRgb(p.low),mid:hexRgb(p.mid),high:hexRgb(p.high)}
 }
 return themeRgbCache[name]
}

/* Real 3-Band Spectral Waveform Renderer (Blended Low / Mid / High + HiDPI) */
function plot(canvas,d,pos,scroll){
 const w=canvas.clientWidth,h=canvas.clientHeight
 if(!w||!h||!d.peaks||!(d.duration>0))return
 const dpr=Math.min(2,(typeof window!=='undefined'&&window.devicePixelRatio)||1)
 const bw=Math.max(1,Math.round(w*dpr)),bh=Math.max(1,Math.round(h*dpr))
 if(canvas.width!==bw||canvas.height!==bh){canvas.width=bw;canvas.height=bh}
 const c=canvas.getContext('2d')
 if(typeof c.setTransform==='function')c.setTransform(dpr,0,0,dpr,0,0)
 c.clearRect(0,0,w,h)
 // Keep scrolling seconds-per-pixel consistent across short & long tracks for phase alignment
 const zoom=Math.max(1,waveZoom),rate=d.rate>0?d.rate:1
 const span=scroll?((12*rate/zoom)/d.duration):1,start=scroll?pos-span/2:0
 if(!(span>0))return
 const len=d.peaks.length,hasBands=Boolean(d.low&&d.mid&&d.high)

 c.globalAlpha=1
 c.fillStyle='rgba(255,255,255,0.06)'
 c.fillRect(0,Math.floor(h/2),w,1)

 if(d.loop){
  const lx1=((d.loop[0]/d.duration-start)/span)*w
  const lx2=((d.loop[1]/d.duration-start)/span)*w
  const lw=Math.max(2,lx2-lx1)
  c.globalAlpha=.18;c.fillStyle='#1685f8';c.fillRect(lx1,0,lw,h)
  c.globalAlpha=.75;c.fillStyle='#20d8ff';c.fillRect(lx1,0,1.5,h);c.fillRect(lx1+lw-1.5,0,1.5,h)
 }

 const pal=THEMES[activeTheme]||THEMES.electric
 const rgb=themeRgb(activeTheme)
 const playX=scroll?w*0.5:w*pos
 const binsPerPx=(len*span)/w
 const cols=Math.ceil(w)
 for(let x=0;x<cols;x++){
  const f0=(start+x*span/w)*len
  const j=Math.floor(f0)
  if(j>=len)break
  const end=Math.min(len,Math.max(j+1,Math.ceil(f0+binsPerPx)))
  if(end<=0)continue
  const s0=Math.max(0,j)
  const step=Math.max(1,Math.floor((end-s0)/16))
  let pk=0,lo=0,md=0,hi=0
  for(let k=s0;k<end;k+=step){
   if(d.peaks[k]>pk)pk=d.peaks[k]
   if(hasBands){if(d.low[k]>lo)lo=d.low[k];if(d.mid[k]>md)md=d.mid[k];if(d.high[k]>hi)hi=d.high[k]}
  }
  const past=x<playX
  const baseAlpha=scroll?(past?0.74:0.98):(past?0.38:0.96)
  if(hasBands){
   // Boost mid/high weights slightly to compensate for natural pink-noise spectral roll-off
   const wLo=lo,wMd=md*1.35,wHi=hi*1.75
   const sum=wLo+wMd+wHi
   const env=Math.min(1,Math.max(pk,lo*0.95,md*0.9,hi*0.85))
   if(env>0.008){
    let r=rgb.low[0],g=rgb.low[1],b=rgb.low[2]
    if(sum>0.001){
     r=Math.round((rgb.low[0]*wLo+rgb.mid[0]*wMd+rgb.high[0]*wHi)/sum)
     g=Math.round((rgb.low[1]*wLo+rgb.mid[1]*wMd+rgb.high[1]*wHi)/sum)
     b=Math.round((rgb.low[2]*wLo+rgb.mid[2]*wMd+rgb.high[2]*wHi)/sum)
    }
    const bh=Math.max(1.5,env*(h-2)*0.94)
    c.globalAlpha=baseAlpha
    c.fillStyle=`rgb(${r},${g},${b})`
    c.fillRect(x,(h-bh)/2,1,bh)
    if(md>0.025){
     const mh=Math.max(1,Math.min(bh*0.82,md*h*0.72))
     c.globalAlpha=baseAlpha*0.42
     c.fillStyle=pal.mid
     c.fillRect(x,(h-mh)/2,1,mh)
    }
    if(hi>0.025){
     const hh=Math.max(1,Math.min(bh*0.58,hi*h*0.52))
     c.globalAlpha=baseAlpha*0.55
     c.fillStyle=pal.high
     c.fillRect(x,(h-hh)/2,1,hh)
    }
   }
  }else if(pk>0.008){
   const bh=Math.max(1.5,pk*(h-2))
   c.globalAlpha=baseAlpha
   c.fillStyle=DECK_COLORS[d.id]
   c.fillRect(x,(h-bh)/2,1,bh)
  }
 }
 if(d.bpm>0){
  const beat=60/d.bpm,tStart=start*d.duration,tEnd=(start+span)*d.duration
  const first=Math.ceil((tStart-(d.beatOffset||0))/beat)
  for(let b=first;;b++){
   const bt=(d.beatOffset||0)+b*beat
   if(bt>tEnd)break
   if(bt<0)continue
   const bx=((bt/d.duration-start)/span)*w
   const isBar=((b%4)+4)%4===0
   c.globalAlpha=isBar?.68:.25
   c.fillStyle=isBar?'#64748b':'#334155'
   c.fillRect(bx,0,isBar?1.5:1,h)
   if(scroll&&isBar&&h>=42){
    c.globalAlpha=.75;c.fillStyle='#94a3b8';c.font='bold 9px monospace'
    c.fillText(String(Math.floor(b/4)+1),bx+3,10)
   }
   if(scroll){
    c.globalAlpha=.9;c.fillStyle=DECK_COLORS[d.id]
    c.fillRect(bx-1,d.id%2===0?h-4:0,2,4)
   }
  }
 }
 if(Array.isArray(d.pads)){
  c.globalAlpha=.95
  d.pads.forEach((cp,idx)=>{
   if(cp==null)return
   const cx=((cp/d.duration-start)/span)*w
   if(cx>=0&&cx<=w){c.fillStyle=PAD_COLORS[idx%8];c.fillRect(cx,0,2,h*.4)}
  })
 }
 c.globalAlpha=1;c.fillStyle=pal.playhead;c.fillRect(playX-(scroll?1:0),0,2,h)
}

function graph(d){
 const f=(type,freq)=>{const n=ctx.createBiquadFilter();n.type=type;n.frequency.value=freq;n.Q.value=.7;return n}
 d.trim=ctx.createGain();d.trim.gain.value=1
 d.input=ctx.createGain()
 d.kl=null
 if(keylockReady&&typeof AudioWorkletNode!=='undefined'){
  try{d.kl=new AudioWorkletNode(ctx,'fila-keylock',{outputChannelCount:[2]});d.input.connect(d.kl).connect(d.trim)}catch{d.kl=null}
 }
 if(!d.kl)d.input.connect(d.trim)
 d.eq={low:f('lowshelf',220),mid:f('peaking',1100),high:f('highshelf',4200)}
 d.hp=f('highpass',12);d.lp=f('lowpass',Math.min(21000,ctx.sampleRate*.49))
 d.vol=ctx.createGain();d.vol.gain.value=.85;d.fader=ctx.createGain()
 d.trim.connect(d.eq.low).connect(d.eq.mid).connect(d.eq.high).connect(d.hp).connect(d.lp)
 let tail=d.lp
 d.effects=fxState.map(()=>{
  const hp=f('highpass',12),lp=f('lowpass',Math.min(21000,ctx.sampleRate*.49))
  const delay=ctx.createDelay(2),feedback=ctx.createGain(),wet=ctx.createGain()
  wet.gain.value=feedback.gain.value=0
  tail.connect(hp).connect(lp);tail=lp
  lp.connect(delay).connect(wet).connect(d.vol)
  delay.connect(feedback).connect(delay)
  return {hp,lp,delay,feedback,wet}
 })
 tail.connect(d.vol).connect(d.fader).connect(master)
 // Pre-crossfader PFL tap feeding the headphone cue bus.
 d.cueTap=ctx.createGain();d.cueTap.gain.value=d.pfl?1:0
 d.vol.connect(d.cueTap)
 if(cueBus)d.cueTap.connect(cueBus)
 d.syncKeyLock?.()
 document.querySelectorAll('[data-ch="'+d.id+'"] [data-mx]').forEach(ctrl=>ctrl.oninput())
 d.meter=meter(d.vol);fade()
}

function deck(id,slotSelector,isRight=false){
 const el=$('#deck-tpl').content.firstElementChild.cloneNode(true)
 const q=s=>el.querySelector(s),btn=name=>q('[data-act="'+name+'"]')
 if(isRight)el.classList.add('deck-right')
 el.style.setProperty('--c',DECK_COLORS[id])
 q('.deck-id').textContent='ABCD'[id]
 $(slotSelector).append(el)

 const wave=document.createElement('canvas')
 wave.hidden=id>1
 $('#waves').append(wave)

 const overview=q('.overview'),jog=q('.jog'),tempo=btn('tempo')
 const readout=document.createElement("small");readout.className="live-time";q(".jog em").append(readout)
 const d={el,wave,id,rate:1,offset:0,duration:0,bpm:0,beatOffset:0,key:'',camelot:'',energy:0,pfl:false,slip:false,loop:null,pads:[],cueNames:[...DEFAULT_CUE_LABELS],activePadFx:-1,trackId:null,trackName:''}
 try{
  const savedNames=JSON.parse(localStorage.getItem('djfila.cuelabels.'+id)||'null')
  if(Array.isArray(savedNames)&&savedNames.length===8)d.cueNames=savedNames.map((s,k)=>String(s||DEFAULT_CUE_LABELS[k]).slice(0,12))
 }catch{}
 decks.push(d)
 let vinyl=true,bend=1,recovery=0,source,at=0,cue=0,mark=0,scrub,busy=false,padMode='cue',rollRestore=null

 function position(){
  let t=d.offset+(source?(ctx.currentTime-at)*d.rate*bend:0)
  if(d.loop&&t>=d.loop[1])t=d.loop[0]+(t-d.loop[0])%(d.loop[1]-d.loop[0])
  return Math.max(0,Math.min(d.duration,t))
 }
 d.position=position
 d.isPlaying=()=>Boolean(source)
 function pause(){
  if(source){d.offset=position();source.onended=null;source.stop();source.disconnect();source=null}
  btn('play').textContent='▶ PLAY';btn('play').classList.remove('playing')
 }
 d.pause=pause
 function start(){
  if(!d.buffer||source)return
  if(d.offset>=d.duration)d.offset=0
  const s=source=ctx.createBufferSource();s.buffer=d.buffer;s.playbackRate.value=d.rate*bend
  if(d.loop){s.loop=true;s.loopStart=d.loop[0];s.loopEnd=d.loop[1]}
  s.connect(d.input||d.trim);at=ctx.currentTime
  s.onended=()=>{if(source===s){pause();d.offset=0}}
  s.start(at,d.offset);btn('play').textContent='Ⅱ PAUSE';btn('play').classList.add('playing')
  if(d.trackId)library.markPlayed(d.trackId).catch(()=>{})
 }
 d.start=start
 d.togglePlay=async()=>{if(!d.buffer)return;await ctx.resume();source?pause():start()}
 function seek(t,keep=false){
  const resume=!!source;pause()
  if(!keep)d.loop=null
  d.offset=Math.max(0,Math.min(d.duration,t))
  if(resume)start()
 }
 function changeRate(r){
  d.offset=position();at=ctx.currentTime;d.rate=r
  if(source)source.playbackRate.value=r*bend
  d.syncKeyLock()
  fxState.forEach((s,i)=>{if(s.target===id)applyFx(i)})
  q('.pitch-lbl').textContent=(r*100).toFixed(1)+'%'
 }
 d.keyLock=false
 d.syncKeyLock=()=>{
  const p=d.kl?.parameters?.get('ratio')
  if(p)p.setTargetAtTime(d.keyLock?Math.max(.25,Math.min(4,1/(d.rate*bend))):1,ctx.currentTime,.01)
 }
 btn('mt').onclick=()=>{
  d.keyLock=!d.keyLock
  btn('mt').classList.toggle('active',d.keyLock);btn('mt').setAttribute('aria-pressed',String(d.keyLock))
  if(d.keyLock&&!d.kl&&ctx)notice('Key Lock needs AudioWorklet support in this browser.')
  d.syncKeyLock()
 }
 btn('pfl').onclick=()=>{
  d.pfl=!d.pfl
  btn('pfl').classList.toggle('active',d.pfl);btn('pfl').setAttribute('aria-pressed',String(d.pfl))
  if(d.cueTap)smooth(d.cueTap.gain,d.pfl?1:0)
  if(d.pfl&&!splitCueOn)notice('PFL armed: enable Split Cue to hear it on the right channel.')
 }
 tempo.oninput=()=>changeRate(+tempo.value/100)
 btn('reset').onclick=tempo.ondblclick=()=>{tempo.value=100;changeRate(1)}

 function persistTrack(){
  if(!d.trackId)return
  library.saveTrack({id:d.trackId,name:d.trackName,duration:d.duration,bpm:d.bpm,beatOffset:d.beatOffset,key:d.key,camelot:d.camelot,energy:d.energy,cues:d.pads})
   .then(()=>library.listTracks()).then(list=>{libraryItems=list;renderLibrary();updateStoragePill()}).catch(()=>{})
 }

 const file=q('input[type=file]')
 btn('load').onclick=()=>file.click()
 file.onchange=()=>{load(file.files[0]);file.value=''}
 el.ondragover=e=>e.preventDefault()
 el.ondrop=e=>{e.preventDefault();load(e.dataTransfer.files[0])}

 async function load(f,existingId=null){
  if(uiLocked||!f||busy)return
  if(id<2)setAutomix(false)
  busy=true;btn('load').disabled=true;btn('load').textContent='Reading…'
  let worker
  try{
   if(f.size>150*1024*1024)throw Error('File exceeds 150 MiB.')
   await audio();notice('Analyzing '+f.name)
   const buffer=await ctx.decodeAudioData(await f.arrayBuffer())
   if(!buffer.length||buffer.duration>900||buffer.numberOfChannels>2)throw Error('Use mono/stereo audio under 15 minutes.')
   worker=new Worker('/analysis.js',{type:'module'})
   const channels=Array.from({length:buffer.numberOfChannels},(_,i)=>buffer.getChannelData(i).slice())
   const result=await new Promise((resolve,reject)=>{
    worker.onmessage=e=>resolve(e.data);worker.onerror=()=>reject(Error('Analysis failed'))
    worker.postMessage({channels,rate:buffer.sampleRate},channels.map(c=>c.buffer))
   })
   if(!d.trim)graph(d)
   const idKey=existingId||trackKey(f.name,f.size,f.lastModified)
   const stored=await library.getTrack(idKey).catch(()=>null)
   const shouldCopy=!existingId&&Boolean($('#opfs-copy')?.checked)
   const storedOffline=existingId?true:(shouldCopy?await library.storeAudioCopy(idKey,f):Boolean(stored?.storedOffline))
   pause();d.loop=null;d.pads=Array.isArray(stored?.cues)?stored.cues.slice(0,8):[];cue=mark=d.offset=0
   d.buffer=buffer;d.duration=buffer.duration;d.trackId=idKey;d.trackName=f.name
   Object.assign(d,result);d.beatOffset=stored?.beatOffset??result.beatOffset??0
   tempo.value=100;changeRate(1)
   q('h2').textContent=f.name
   q('.orig-bpm').textContent=d.bpm?`${d.bpm.toFixed(1)} BPM`:'— BPM'
   q('.key-pill').textContent=d.camelot?`${d.camelot} ${d.key}`:'—'
   q('fieldset').disabled=false
   renderPads()
   try{await library.saveTrack({id:idKey,name:f.name,size:f.size,duration:d.duration,bpm:d.bpm,beatOffset:d.beatOffset,key:d.key,camelot:d.camelot,energy:d.energy,cues:d.pads,storedOffline})
   libraryItems=await library.listTracks();renderLibrary();updateStoragePill()
   }catch{notice('Track loaded. Offline storage unavailable.');return}
   notice(`Deck ${'ABCD'[id]} loaded · ${d.bpm?d.bpm.toFixed(1)+' BPM':'No BPM'}${d.camelot?' · '+d.camelot+' '+d.key:''}`)
  }catch(e){notice('Import failed: '+e.message)}finally{worker?.terminate();busy=false;btn('load').disabled=false;btn('load').textContent='＋ Import'}
 }
 d.loadFile=load

 btn('play').onclick=d.togglePlay
 btn('stop').onclick=()=>{pause();seek(0)}
 btn('set').onclick=()=>{cue=position();notice(`Deck ${'ABCD'[id]} cue set ${clock(cue)}`)}
 btn('cue').onclick=()=>seek(cue)
 btn('slip').onclick=()=>{d.slip=!d.slip;btn('slip').classList.toggle('active',d.slip);btn('slip').setAttribute('aria-pressed',String(d.slip))}
 btn('grid-l').onclick=()=>{d.beatOffset-=0.02;persistTrack();d.draw()}
 btn('grid-r').onclick=()=>{d.beatOffset+=0.02;persistTrack();d.draw()}
 btn('in').onclick=()=>{mark=position();notice('Loop IN '+clock(mark))}
 function setLoop(a,b){
  if(b-a<.04||b>d.duration)return notice('Loop range too short.')
  const resume=!!source;pause();d.loop=[a,b];d.offset=a;if(resume)start()
 }
 btn('out').onclick=()=>setLoop(mark,position())
 btn('loop').onclick=()=>d.loop?seek(position()):setLoop(position(),position()+240/d.bpm)
 btn('back').onclick=()=>d.bpm&&seek(position()-240/d.bpm)
 btn('next').onclick=()=>d.bpm&&seek(position()+240/d.bpm)
 btn('match').onclick=()=>{
  const other=decks[id^1];if(!other.bpm||!d.bpm)return
  const r=other.bpm*other.rate/d.bpm
  if(r<.5||r>2)return notice('Tempo outside 50–200% range')
  tempo.value=r*100;changeRate(r)
  if(other.buffer){
   const ob=60/other.bpm,op=(((other.position()-(other.beatOffset||0))%ob)+ob)%ob/ob
   const mb=60/d.bpm,mp=position(),mph=(((mp-(d.beatOffset||0))%mb)+mb)%mb/mb
   let delta=(op-mph)*mb;if(delta>mb/2)delta-=mb;if(delta<-mb/2)delta+=mb
   seek(mp+delta,true)
  }
  notice(`Deck ${'ABCD'[id]} synced (${(d.bpm*d.rate).toFixed(1)} BPM)${isHarmonicMatch(d.camelot,other.camelot)?' · Harmonic!':''}`)
 }

 const padBtns=[]
 function triggerPadFx(idx){
  if(!d.trim||!ctx)return
  const cur=d.activePadFx
  const fxBank=d.effects?.[0]
  const resetFx=()=>{
   if(fxBank){smooth(fxBank.wet.gain,0);smooth(fxBank.feedback.gain,0);smooth(fxBank.lp.frequency,Math.min(21000,ctx.sampleRate*.49));smooth(fxBank.hp.frequency,12)}
   smooth(d.lp.frequency,Math.min(21000,ctx.sampleRate*.49));smooth(d.hp.frequency,12)
   if(cur===5){tempo.value=100;changeRate(1)}
  }
  if(idx===7||cur===idx){resetFx();d.activePadFx=-1;renderPads();return}
  resetFx();d.activePadFx=idx
  const period=60/((d.bpm||120)*d.rate)
  if(idx<=2&&fxBank){
   const div=[0.5,1,0.75][idx]
   smooth(fxBank.delay.delayTime,Math.min(1.9,Math.max(.05,period*div)))
   smooth(fxBank.feedback.gain,.45);smooth(fxBank.wet.gain,.62)
  }else if(idx===3)smooth(d.lp.frequency,520)
  else if(idx===4)smooth(d.hp.frequency,950)
  else if(idx===5){const nr=Math.max(.5,d.rate*.5);tempo.value=nr*100;changeRate(nr)}
  else if(idx===6){
   if(fxBank){smooth(fxBank.delay.delayTime,Math.max(.05,period*.25));smooth(fxBank.feedback.gain,.42);smooth(fxBank.wet.gain,.55)}
   if(d.bpm)seek(position()-120/d.bpm);d.activePadFx=-1
  }
  renderPads()
 }
 function renderPads(){
  padBtns.forEach((p,i)=>{
   p.style.setProperty('--pad-c',PAD_COLORS[i])
   p.style.borderTop=`2px solid ${PAD_COLORS[i]}`
   if(padMode==='cue'){
    const has=d.pads[i]!=null
    p.textContent=has?`${d.cueNames[i]}`:d.cueNames[i]
    p.classList.toggle('saved',has);p.classList.remove('loop-on')
   }else if(padMode==='loop'){p.textContent=`⟳ ${LOOP_BEATS[i]}`;p.classList.remove('saved','loop-on')}
   else if(padMode==='roll'){p.textContent=`R ${LOOP_BEATS[i]}`;p.classList.remove('saved','loop-on')}
   else if(padMode==='jump'){p.textContent=`${JUMP_BEATS[i]>0?'+':''}${JUMP_BEATS[i]}`;p.classList.remove('saved','loop-on')}
   else if(padMode==='fx'){p.textContent=PAD_FX_LABELS[i];p.classList.remove('saved');p.classList.toggle('loop-on',d.activePadFx===i)}
   else{p.textContent=SFX_PADS[i]?.label||`S${i+1}`;p.classList.remove('saved','loop-on')}
  })
 }
 btn('pad-mode').onchange=e=>{padMode=e.target.value;renderPads()}
 for(let i=0;i<8;i++){
  const p=document.createElement('button');q('.pads').append(p);padBtns.push(p)
  let down=0
  p.onpointerdown=e=>{
   p.setPointerCapture(e.pointerId)
   down=performance.now()
   if(padMode==='roll'&&d.bpm){rollRestore={pos:position(),at:ctx.currentTime,playing:!!source};setLoop(rollRestore.pos,rollRestore.pos+(60/d.bpm)*LOOP_BEATS[i]);p.classList.add('loop-on')}
  }
  p.onpointercancel=p.onlostpointercapture=p.onpointerup=()=>{if(rollRestore!=null&&p.classList.contains('loop-on')){seek(rollRestore.pos+(rollRestore.playing?(ctx.currentTime-rollRestore.at)*d.rate:0),false);rollRestore=null;p.classList.remove('loop-on')}}
  p.onclick=async e=>{
   if(padMode==='cue'){
    if(e.shiftKey||(e.detail&&performance.now()-down>550))delete d.pads[i]
    else if(d.pads[i]!=null)seek(d.pads[i])
    else d.pads[i]=position()
    renderPads();persistTrack()
   }else if(padMode==='loop'&&d.bpm){
    const s=position();setLoop(s,s+(60/d.bpm)*LOOP_BEATS[i]);padBtns.forEach(x=>x.classList.toggle('loop-on',x===p))
   }else if(padMode==='jump'&&d.bpm){seek(position()+(60/d.bpm)*JUMP_BEATS[i])}
   else if(padMode==='fx'){triggerPadFx(i)}
   else if(padMode==='sampler'){
    await audio();triggerSfx(ctx,master,SFX_PADS[i].id)
    p.classList.add('loop-on');setTimeout(()=>p.classList.remove('loop-on'),160)
   }
  }
 }
 renderPads()

 const dragSeek=(canvas,e)=>{if(d.buffer)seek((e.clientX-canvas.getBoundingClientRect().left)/canvas.clientWidth*d.duration)}
 overview.onpointerdown=e=>{overview.setPointerCapture(e.pointerId);dragSeek(overview,e)}
 overview.onpointermove=e=>{if(overview.hasPointerCapture(e.pointerId))dragSeek(overview,e)}
 wave.onpointerdown=e=>{if(!d.buffer)return;wave.setPointerCapture(e.pointerId);wave._x=e.clientX;wave._pos=position()}
 wave.onpointermove=e=>{if(wave.hasPointerCapture(e.pointerId)&&d.buffer&&wave.clientWidth>0){const dx=(e.clientX-wave._x)/wave.clientWidth;seek(wave._pos-dx*(12*d.rate/Math.max(1,waveZoom)))}}

 const angle=e=>{const r=jog.getBoundingClientRect();return Math.atan2(e.clientY-r.top-r.height/2,e.clientX-r.left-r.width/2)}
 function pitch(v){
  d.offset=position();at=ctx.currentTime;bend=v
  if(source)source.playbackRate.value=d.rate*bend
  d.syncKeyLock()
 }
 btn('vinyl').onclick=()=>{
  vinyl=!vinyl;btn('vinyl').textContent=vinyl?'Vinyl':'Jog';btn('vinyl').setAttribute('aria-pressed',vinyl)
 }
 btn('expand').onclick=()=>{
  const on=el.classList.toggle('max-deck')
  btn('expand').textContent=on?'Restore':'Expand'
  if(on)el.scrollTop=0
 }
 jog.onpointerdown=e=>{
  if(uiLocked||!d.buffer||scrub)return
  cancelAnimationFrame(recovery);pitch(1)
  const r=jog.getBoundingClientRect(),radius=Math.hypot(e.clientX-r.left-r.width/2,e.clientY-r.top-r.height/2)/r.width
  if(radius>.505)return
  jog.setPointerCapture(e.pointerId)
  scrub={id:e.pointerId,resume:!!source,a:angle(e),pos:position(),at:ctx.currentTime,time:e.timeStamp,v:0,rim:!vinyl||radius>.414}
  if(!scrub.rim){pause();d.loop=null}
  jog.classList.add('touching')
  if(prefs.buzz)navigator.vibrate?.(9)
 }
 jog.onpointermove=e=>{
  if(scrub?.id!==e.pointerId)return
  const a=angle(e),delta=Math.atan2(Math.sin(a-scrub.a),Math.cos(a-scrub.a)),dt=Math.max(2,e.timeStamp-scrub.time)
  scrub.time=e.timeStamp;scrub.a=a
  const motion=delta/(2*Math.PI)*60/prefs.rpm*prefs.sensitivity
  scrub.v+=(motion*1000/dt-scrub.v)*(1-Math.exp(-dt/prefs.drag))
  if(scrub.rim){pitch(1+Math.max(-.25,Math.min(.25,scrub.v*.065)));return}
  if(Math.abs(delta)<.002)return
  seek(d.offset+motion)
  const n=Math.min(2048,d.buffer.length),b=ctx.createBuffer(d.buffer.numberOfChannels,n,ctx.sampleRate)
  for(let k=0;k<b.numberOfChannels;k++){
   const src=d.buffer.getChannelData(k),dest=b.getChannelData(k)
   for(let j=0;j<n;j++)dest[j]=(src[Math.floor(d.offset*b.sampleRate)+j*Math.sign(delta)]||0)*Math.sin(Math.PI*j/n)*.45
  }
  const s=ctx.createBufferSource();s.buffer=b;s.playbackRate.value=Math.max(.35,Math.min(4,Math.abs(scrub.v)));s.connect(d.trim);s.start()
 }
 jog.onlostpointercapture=()=>{
  jog.classList.remove('touching')
  if(scrub?.rim){
   const st=performance.now(),initial=bend
   function settle(now){
    const k=Math.exp(-(now-st)/prefs.drag)
    pitch(k<.01?1:1+(initial-1)*k)
    if(k>=.01)recovery=requestAnimationFrame(settle)
   }
   recovery=requestAnimationFrame(settle)
  }else if(scrub?.resume){if(d.slip)seek(scrub.pos+(ctx.currentTime-scrub.at)*d.rate);start()}
  scrub=null
 }
 jog.onkeydown=e=>{if(e.key==='ArrowLeft'||e.key==='ArrowRight')seek(position()+(e.key==='ArrowLeft'?-.1:.1))}

 d.draw=()=>{
  if(!d.buffer||(!fourMode&&id>1))return
  const t=position(),frac=t/d.duration
  if(typeof window!=='undefined'){
   if(!window.__phantomWaveState)window.__phantomWaveState=[]
   window.__phantomWaveState[id]={pos:t,duration:d.duration,rate:d.rate,bpm:d.bpm,beatOffset:d.beatOffset||0,playing:!!source,zoom:waveZoom}
  }
  btn('match').disabled=!d.bpm||!decks[id^1].bpm
  btn('back').disabled=btn('next').disabled=!d.bpm
  btn('loop').disabled=!d.loop&&!d.bpm
  for(const p of padBtns)p.disabled=(padMode!=='cue'&&padMode!=='fx'&&padMode!=='sampler')&&!d.bpm
  jog.setAttribute('aria-valuenow',Math.round(frac*100))
  $('#deck-nav').children[id].classList.toggle('live',!!source)
  if(!d.wave.hidden&&!$('#waves').hidden)plot(wave,d,frac,true)
  if(el.parentNode.hidden||!el.clientWidth)return
  q('.time-readout').textContent=`${clock(t)} / ${clock(t-d.duration)}`
  const other=decks[id^1],synced=Boolean(d.bpm&&other?.bpm&&Math.abs(d.bpm*d.rate-other.bpm*other.rate)<=0.15)
  btn('match').classList.toggle('active',synced)
  const curBpm=d.bpm?(d.bpm*d.rate).toFixed(1):'—'
  q('.bpm-readout').textContent=curBpm
  q('.jog-bpm').textContent=d.bpm?(d.bpm*d.rate*bend).toFixed(1):'—.—'
  btn('loop').textContent=d.loop?'EXIT':'LOOP 4'
  const remain=Math.max(0,d.duration-t)
  const tenths=s=>`${Math.floor(s/60).toString().padStart(2,'0')}:${Math.floor(s%60).toString().padStart(2,'0')}.${Math.floor((s%1)*10)}`
  const pSign=(d.rate-1)>=0?'+':''
  readout.textContent=`${pSign}${((d.rate-1)*100).toFixed(1)}%  ±50%\n${tenths(t)}  −${tenths(remain)}`
  const label=scrub?(scrub.rim?'BEND '+Math.round((bend-1)*100)+'%':'SCRATCH'):synced?'SYNC · BPM':d.loop?'LOOP · BPM':remain<15?'ENDING':source?'PLAY · BPM':'BPM'
  q('.jog-info').textContent=(d.camelot?d.camelot+' · ':'')+label
  jog.style.setProperty('--position',frac*360+'deg')
  jog.classList.toggle('ending',!d.loop&&remain<15)
  jog.classList.toggle('looping',!!d.loop)
  const phase=((t-d.beatOffset)*d.bpm/60%1+1)%1
  jog.classList.toggle('beat',!!source&&!!d.bpm&&phase<.18&&prefs.pulse&&!prefs.reduce)
  q('.needle').style.transform='rotate('+t*prefs.rpm*6+'deg)'
  const ticks=q('.cue-ticks'),stamp=d.pads.join(',')+'/'+d.duration
  if(ticks.dataset.stamp!==stamp){
   ticks.dataset.stamp=stamp;ticks.replaceChildren()
   for(const v of d.pads)if(v!=null){const tick=document.createElement('b');tick.style.transform='rotate('+360*v/d.duration+'deg)';ticks.append(tick)}
  }
  plot(overview,d,frac,false)
 }
}

deck(0,'#slot-a',false)
deck(1,'#slot-b',true)
deck(2,'#slot-c',false)
deck(3,'#slot-d',true)
setupDiscs()
arrange()
if(narrow.matches)$('#fx-toggle').click()
$('#theme-select')?.addEventListener('change',e=>applyTheme(e.target.value))
try{applyTheme(localStorage.getItem('djfila.theme')||'electric')}catch{applyTheme('electric')}

// Restore saved session safely (never auto-starts playback)
library.loadSession().then(s=>{
 if(!s)return
 if(typeof s.cross==='number')$('#cross').value=s.cross
 if(typeof s.master==='number')$('#master').value=s.master
 if(s.curve&&$('#xfade-curve'))$('#xfade-curve').value=s.curve
 if(typeof s.zoom==='number'&&s.zoom>=1&&s.zoom<=8){waveZoom=s.zoom;$('#zoom-val').textContent=waveZoom+'×'}
 if(s.four)$('#mode').click()
}).catch(()=>{})

window.addEventListener('keydown',e=>{
 if(uiLocked||e.ctrlKey||e.metaKey||e.altKey||e.repeat)return
 if(e.target&&['INPUT','TEXTAREA','SELECT','BUTTON'].includes(e.target.tagName))return
 if(e.key==='q'||e.key==='Q')decks[0]?.togglePlay()
 else if(e.key==='p'||e.key==='P')decks[1]?.togglePlay()
 else if(e.key==='f'||e.key==='F'){$('#full')?.click()}
 else if(e.key===' '){e.preventDefault();for(const d of decks)d.pause()}
})

let last=0
function frame(now){
 if(now-last>(prefs.reduce?40:15)){
  last=now
  for(const d of decks)d.draw()
  for(const d of decks)if(d.meter)$('#meter-'+'abcd'[d.id]).value=d.meter()
  if(monitor)$('#level').value=monitor()
  $('#clip-badge').hidden=!clippedAt||now-clippedAt>900
  $('#gr-pill').textContent='GR '+Math.round(limiterGr*100)+'%'
  if(automixOn&&!automixBusy&&decks[0].buffer&&decks[1].buffer){
   const a=decks[0],b=decks[1],x=+$('#cross').value
   if(!a.loop&&a.isPlaying()&&!b.isPlaying()&&a.duration-a.position()<10&&x<50){
    automixBusy=true;b.start()
    const st=performance.now(),initial=x
    const tick=()=>{
     if(!automixOn){automixBusy=false;return}
     const p=Math.min(1,(performance.now()-st)/8000)
     $('#cross').value=Math.round(initial+(100-initial)*p);fade()
     if(p<1)requestAnimationFrame(tick);else{a.pause();automixBusy=false}
    }
    requestAnimationFrame(tick)
   }
  }
 }
 requestAnimationFrame(frame)
}
requestAnimationFrame(frame)
