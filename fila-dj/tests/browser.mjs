import test from 'node:test'
import assert from 'node:assert/strict'
import {generateKeyPairSync,sign} from 'node:crypto'
import {readFileSync} from 'node:fs'
import vm from 'node:vm'
import {analyze,detectKeyFromSamples,isHarmonicMatch} from '../web/analysis.js'
import {createScreenState,deckVisible,nextLayout,viewportSummary,performanceViewport} from '../web/screen.js'
import {createLocalLibrary,filterTracks,trackKey} from '../web/library.js'
import {createMidiController,midiMessageKey} from '../web/midi.js'
import {SFX_PADS} from '../web/sfx.js'
import {validate} from '../server/release.mjs'
import {handler} from '../server/app.mjs'
test('analysis measures actual channel peaks, rejects silence and detects periodic impulses',()=>{
 const left=new Float32Array(80000),right=left.slice()
 assert.equal(analyze([left],8000).bpm,0)
 for(let i=0;i<left.length;i+=4000)right[i]=-.75
 const result=analyze([left,right],8000)
 assert.equal(result.bpm,120);assert.equal(result.peaks[0],.75)
 assert.equal(result.peaks[1],0)
 assert.equal(typeof result.beatOffset,'number')
 assert.ok(result.beatOffset>=0 && result.beatOffset<0.5)
 assert.equal(result.low.length,4096)
 assert.equal(result.mid.length,4096)
 assert.equal(result.high.length,4096)
})
test('analysis isolates low bass from high treble for spectral waveform blending',()=>{
 const rate=48000,n=rate
 const bass=new Float32Array(n),treble=new Float32Array(n)
 for(let i=0;i<n;i++){
  bass[i]=0.8*Math.sin(2*Math.PI*70*i/rate)
  treble[i]=0.8*Math.sin(2*Math.PI*9000*i/rate)
 }
 const rBass=analyze([bass],rate),rTreble=analyze([treble],rate)
 const avg=a=>{let s=0;for(let i=200;i<a.length;i++)s+=a[i];return s/(a.length-200)}
 assert.ok(avg(rBass.low)>avg(rBass.high)*3,'bass should dominate low band')
 assert.ok(avg(rTreble.high)>avg(rTreble.low)*4,'treble should dominate high band, not leak into low')
})
test('worklet clamps both channels, emits silence on disconnect',()=>{
 let Master
 vm.runInNewContext(readFileSync('web/master.js','utf8'),{AudioWorkletProcessor:class{},registerProcessor:(name,c)=>Master=c})
 const out=[new Float32Array(2),new Float32Array(2)],node=new Master()
 node.process([[[2,-2],[.5,0]]],[out])
 assert.ok(Math.abs(out[0][0]-.98)<1e-6&&Math.abs(out[0][1]+.98)<1e-6)
 assert.equal(out[1][0],.5)
 node.process([[]],[out]);assert.equal(out[1][0],0)
})
test('key lock worklet passes through at ratio 1 and restores pitch when shifted',()=>{
 let KeyLock
 vm.runInNewContext(readFileSync('web/keylock.js','utf8'),{AudioWorkletProcessor:class{},registerProcessor:(name,c)=>{assert.equal(name,'fila-keylock');KeyLock=c}})
 const rate=48000
 function run(ratio,freq){
  const node=new KeyLock(),mono=[]
  for(let b=0;b<600;b++){
   const inL=new Float32Array(128)
   for(let n=0;n<128;n++)inL[n]=.5*Math.sin(2*Math.PI*freq*(b*128+n)/rate)
   const out=[new Float32Array(128),new Float32Array(128)]
   node.process([[inL,inL]],[out],{ratio:new Float32Array([ratio])})
   mono.push(...out[0])
  }
  return mono
 }
 const pass=run(1,440)
 assert.ok(Math.abs(pass[1000]-.5*Math.sin(2*Math.PI*440*1000/rate))<1e-6)
 const zc=s=>{let c=0;for(let i=4801;i<s.length;i++)if((s[i-1]<0)!==(s[i]<0))c++;return c/2/((s.length-4801)/rate)}
 // A deck playing at 1.25x shifts 440 Hz to 550 Hz; key lock ratio 1/1.25 brings it back.
 const f=zc(run(1/1.25,550))
 assert.ok(Math.abs(f-440)<440*.06,'restored pitch '+f)
})
test('production manifest signature and policy, no real release published',()=>{
 const {publicKey,privateKey}=generateKeyPairSync('rsa',{modulusLength:2048})
 const origin='https://test.invalid',cert='a'.repeat(64),sha256='b'.repeat(64)
 const m={schemaVersion:1,applicationId:'org.filadj.studio',platform:'android',channel:'stable',versionName:'0.2.0',versionCode:2,minimumAndroidVersion:28,minimumSupportedVersionCode:1,releaseDate:new Date().toISOString(),downloadUrl:origin+'/apk/'+sha256+'.apk',fileSize:123,sha256,signingCertificateFingerprint:cert,releaseNotes:'test',mandatoryUpdate:false}
 function check(changes={},invalid=false,ch='stable'){
  const raw=Buffer.from(JSON.stringify({...m,...changes})),sig=sign('sha256',raw,privateKey)
  if(invalid)sig[0]^=1
  return validate(raw,sig.toString('base64'),publicKey,origin,ch,cert)
 }
 assert.equal(check().versionCode,2);assert.equal(check({channel:'alpha'},false,'alpha').channel,'alpha');assert.throws(()=>check({},true))
 for(const bad of [{applicationId:'wrong'},{versionCode:0},{channel:'beta'},{signingCertificateFingerprint:sha256},{minimumSupportedVersionCode:3},{downloadUrl:'http://test.invalid/x'},{fileSize:-2},{sha256:'bad'}])assert.throws(()=>check(bad))
})
test('routes, protected console, no release fallback or filesystem exposure',()=>{
 function request(url,method='GET'){
  let result
  handler({url,method,headers:{}},{setHeader(){},writeHead(status){result=status},end(){}})
  return result
 }
 for(const path of ['/','/studio','/studio/','/studio.html','/downloads','/releases','/master.js','/keylock.js','/analysis.js','/screen.js','/library.js','/midi.js','/sfx.js','/sw.js','/manifest.webmanifest','/studio.js','/style.css','/assets/djfila-logo.png'])assert.equal(request(path),200)
 assert.equal(request('/favicon.ico'),204)
 for(const method of ['GET','POST','DELETE'])assert.equal(request('/developer',method),401)
 assert.equal(request('/developer/publish','POST'),401)
 assert.equal(request('/developer/client.js'),401)
 for(const path of ['/api/updates/android/alpha','/api/updates/android/stable','/api/updates/android/beta','/../version.cmake','/server/app.mjs'])assert.equal(request(path),404)
 assert.equal(request('/api/updates/android/alpha','POST'),405)
 assert.equal(request('/api/updates/android/stable','POST'),405)
})
test('offline local library, SFX pads and DjFila branding',async()=>{
 const lib=createLocalLibrary()
 const id=trackKey('club_mix.mp3',1024,99)
 await lib.saveTrack({id,name:'club_mix.mp3',bpm:124,duration:180,cues:[12,48]})
 const all=await lib.listTracks()
 assert.equal(all.length,1)
 assert.equal(filterTracks(all,'124').length,1)
 assert.equal(filterTracks(all,'missing').length,0)
 await lib.deleteTrack(id)
 assert.equal((await lib.listTracks()).length,0)
 assert.equal(SFX_PADS.length,8)
 const manifest=JSON.parse(readFileSync('web/manifest.webmanifest','utf8'))
 assert.equal(manifest.short_name,'DjFila')
 const studioHtml=readFileSync('web/studio.html','utf8')
 assert.ok(studioHtml.includes('DjFila'))
 assert.ok(studioHtml.includes('id="sfx-grid"'))
 assert.ok(studioHtml.includes('id="lib-search"'))
 assert.ok(studioHtml.includes('id="clip-badge"'))
 assert.ok(studioHtml.includes('id="automix"'))
 assert.ok(studioHtml.includes('id="xfade-curve"'))
 assert.ok(studioHtml.includes('id="zoom-in"'))
})
test('harmonic key matching, Camelot detection, MIDI mappings and session recovery',async()=>{
 assert.equal(isHarmonicMatch('8A','8A'),true)
 assert.equal(isHarmonicMatch('8A','9A'),true)
 assert.equal(isHarmonicMatch('8A','8B'),true)
 assert.equal(isHarmonicMatch('12A','1A'),true)
 assert.equal(isHarmonicMatch('8A','3B'),false)
 const rate=8000,tone=new Float32Array(rate*2)
 for(let i=0;i<tone.length;i++)tone[i]=Math.sin(2*Math.PI*261.63*i/rate)+0.5*Math.sin(2*Math.PI*329.63*i/rate)+0.5*Math.sin(2*Math.PI*392.0*i/rate)
 const keyInfo=detectKeyFromSamples(tone,rate)
 assert.ok(keyInfo.key.length>0 && /[AB]$/.test(keyInfo.camelot))
 const midi=createMidiController({onControl(){},onStatus(){}})
 assert.equal(midiMessageKey(0xb0,7),'b0:1:7')
 midi.map('b0:1:7','cross')
 const roundtrip=midi.exportProfile()
 assert.equal(midi.importProfile(roundtrip),1)
 const lib=createLocalLibrary()
 await lib.saveSession({cross:62,curve:'sharp',zoom:4})
 const restored=await lib.loadSession()
 assert.equal(restored.cross,62)
 assert.equal(restored.curve,'sharp')
 assert.equal(restored.zoom,4)
})
test('screen management layouts, focus deck clamping, viewport summary and electric blue theme',()=>{
 const defaults=createScreenState()
 assert.deepEqual(defaults,{layout:'auto',four:false,focusDeck:0,compact:false,waves:true,awake:false})
 assert.equal(nextLayout('auto'),'split')
 assert.equal(nextLayout('split'),'focus')
 assert.equal(nextLayout('focus'),'auto')
 const clamped=createScreenState({layout:'focus',four:false,focusDeck:3,compact:true,waves:false,awake:true})
 assert.equal(clamped.focusDeck,0)
 assert.equal(deckVisible(clamped,0),true)
 assert.equal(deckVisible(clamped,1),false)
 assert.equal(deckVisible(clamped,2),false)
 const fourFocus=createScreenState({layout:'focus',four:true,focusDeck:2})
 assert.equal(deckVisible(fourFocus,2),true)
 assert.equal(deckVisible(fourFocus,0),false)
 assert.equal(viewportSummary(1280,720),'1280×720 · Landscape')
 assert.equal(viewportSummary(390,844),'390×844 · Portrait')
 const css=readFileSync('web/style.css','utf8')
 assert.match(css,/--deck-a:\s*#00a8e8/i)
 assert.match(css,/--deck-b:\s*#fd8b00/i)
 assert.match(css,/data-theme="acid"/i)
 assert.match(css,/--deck-a:\s*#aff751/i)
 assert.match(css,/data-theme="daylight"/i)
 assert.match(css,/--deck-a:\s*#1d4ed8/i)
 const html=readFileSync('web/studio.html','utf8')
 for(const id of ['theme-select','fx-rack','waves-toggle','awake','viewport-badge','lib-tbody'])assert.ok(html.includes(`id="${id}"`))
})

test('touch performance layout selection preserves desktop and four-deck studio',()=>{
 for(const [w,h] of [[320,580],[360,640],[390,844],[430,932],[550,860]])assert.equal(performanceViewport(w,h),'portrait')
 for(const [w,h] of [[640,320],[852,393],[896,414]])assert.equal(performanceViewport(w,h),'landscape')
 for(const [w,h] of [[300,500],[390,500],[1366,768],[800,900]])assert.equal(performanceViewport(w,h),null)
 assert.equal(performanceViewport(390,844,true),null)
 assert.equal(performanceViewport(852,393,true),null)
})
