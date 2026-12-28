'use strict'
const $=id=>document.getElementById(id)
const all=s=>[...document.querySelectorAll(s)]
function setText(id,value){
 const node=$(id)
 if(node.textContent!==value)node.textContent=value
}
const esc=s=>String(s).replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;')
const time=t=>[Math.floor(t/3600),Math.floor(t/60)%60,Math.floor(t)%60].map(n=>String(n).padStart(2,'0')).join(':')
const pct=n=>n==null?'—':Math.round(n*100)+'%'
const ratio=(a,b)=>b?pct(a/b):'—'
const labels={stressed:'Stressed',happy:'Happy',sad:'Sad',angry:'Angry',surprised:'Surprised',fearful:'Fearful',disgusted:'Disgusted',neutral:'Neutral',calm:'Calm',tired:'Tired',focused:'Focused',scripted_false:'Scripted false'}
const expressions={expression_joy:'Joy',expression_sadness:'Sadness',expression_anger:'Anger',expression_surprise:'Surprise',expression_fear:'Fear',expression_disgust:'Disgust',expression_neutral:'Neutral'}
const measures={...expressions,facial_tension:'Facial tension',smile:'Smile',brow_raise:'Brow raise',eye_closure:'Eye closure',mouth_motion:'Lip motion',head_turn:'Head turn',shoulder_tilt:'Shoulder tilt',hand_motion:'Hand motion',torso_motion:'Torso motion',frown:'Frown',lips_pressed:'Lip press',brow_lower:'Brow lower',pucker:'Lip pucker',cheek_raise:'Cheek lift',jaw_open:'Jaw opening',hands_raised:'Hand height',scene_change:'Scene change'}
let modelControls
let mode='both',info={},file=null,phase='idle',seq=-1,overlay=true,ref,last={},timer,toastTimer,requesting=false
let gameBusy=false,gameRevision=0,gameExpiry,ending=false
const active=()=>['running','starting','finishing'].includes(phase)
const done=()=>['done','failed'].includes(phase)
const videoSelected=()=>mode!=='mic'&&(mode!=='file'||$('withVideo').checked)
async function call(key,args={}){
 return JSON.parse(await window.webkit.messageHandlers.lie2me.postMessage(JSON.stringify({key,args})))
}
function toast(msg){
 $('toast').textContent=msg;$('toast').hidden=false
 clearTimeout(toastTimer);toastTimer=setTimeout(()=>$('toast').hidden=true,5500)
}
const on=(id,fn)=>$(id).addEventListener('click',async()=>{try{await fn()}catch(e){toast(e.message)}})
function tab(id){
 for(const t of all('[data-tab]')){const ok=t.dataset.tab===id;t.classList.toggle('selected',ok);$(t.dataset.tab).hidden=!ok}
 if(id==='lab')call('refs').then(renderRef).catch(e=>toast(e.message))
 window.scrollTo(0,0)
}
all('[data-tab]').forEach(t=>t.onclick=()=>tab(t.dataset.tab))
on('explain',()=>$('resultsHelp').showModal())
on('showSetup',()=>tab('setup'))
function device(dev){
 for(const [key,id,title] of [['cameras','camera','No camera found'],['mics','mic','No microphone found']]){
  const old=$(id).value
  $(id).replaceChildren(...(dev[key].length?dev[key]:[{name:title,id:''}]).map(x=>new Option(x.name,x.id)))
  if(old&&dev[key].find(x=>x.id===old))$(id).value=old
 }
}
function pick(m){
 mode=m
 for(const b of all('[data-mode]'))b.classList.toggle('chosen',m===b.dataset.mode)
 $('devices').hidden=m==='file'
 $('micRow').hidden=m==='camera'
 $('camRow').hidden=m==='mic'
 $('fileRow').hidden=m!=='file'
 $('repairRow').hidden=m!=='file'
 $('languageRow').hidden=m==='camera'||(m==='file'&&!$('withAudio').checked)
 $('quality').textContent=m==='mic'?'Microphone preview':m==='file'?'Playback runs at the original speed':$('camera').value?'Position one face in the frame':'No camera found'
 const audioOnly=!videoSelected()
 $('mesh').hidden=audioOnly
 $('title').textContent=m==='file'?'File analysis':'Live analysis'
 portrait(audioOnly)
 $('sessionOptions').hidden=active()||done()||m==='camera'
 if(phase==='idle'){renderGame();renderExpressions(null,!audioOnly,false)}
}
all('[data-mode]').forEach(t=>t.onclick=()=>pick(t.dataset.mode))
function select(f){
 if(!f)return
 file=f;$('fileName').textContent=f.name
 for(const k of ['Video','Audio']){
  const x=$('with'+k);x.disabled=!f.tracks.includes(k.toLowerCase());x.checked=!x.disabled
 }
 pick('file')
}
$('withAudio').addEventListener('change',()=>pick(mode))
$('withVideo').addEventListener('change',()=>pick(mode))
$('game').addEventListener('change',()=>changeGame('game'))
on('calibrate',()=>changeGame('calibrate'))
on('select',async()=>select(await call('file')))
on('refresh',async()=>{device(await call('devices'));if(phase==='idle')pick(mode);toast('Device list refreshed')})
function group(id,title,keys){
 return '<div class="metricGroup '+id+'"><div class="section"><i>'+glyph(id)+'</i>'+title+'<span class="status" id="'+id+'Status"></span></div>'+keys.map(k=>'<div class="metric">'+measures[k]+'<div class="meter"><div id="bar'+k+'"></div></div><b id="val'+k+'">—</b></div>').join('')+'</div>'
}
const face=['smile','brow_raise','eye_closure','mouth_motion'],body=['head_turn','shoulder_tilt','hand_motion','torso_motion']
$('meters').innerHTML=group('face','Facial expression',face)+group('body','Body language',body)
$('expressionRows').innerHTML=Object.entries(expressions).map(([k,name])=>
 '<div class="expressionRow"><span>'+name+'</span><div class="meter"><div id="bar'+k+'"></div></div><b id="val'+k+'">—</b></div>').join('')
// One row for each part of the baseline change. The dial combines them.
const channelMeters=['Voice','Face','Body'].map(name=>{
 const row=document.createElement('div')
 row.innerHTML='<span>'+name+'</span><b>—</b><div class="meter"><div></div></div>'
 $('gameChannels').append(row)
 return {name,row,value:row.querySelector('b'),bar:row.querySelector('.meter div')}
})
const expressionMeters=[...Object.keys(expressions),'facial_tension'].map(key=>({
 key,bar:$('bar'+key),value:$('val'+key),row:$('val'+key).parentElement
}))
function renderExpressions(s,hasVideo,final){
 // Show the selected model on standby. Once started, use the session's own
 // model state, even if the user changes preferences after the session ends.
 const enabled=s?null:modelControls?.enabled()||[]
 const vision=s?s.models?.vision:enabled.includes('vision')?'ready':'off'
 const expression=s?s.models?.expression:enabled.includes('expression')?'ready':'off'
 const loading=vision==='loading'||expression==='loading'
 const kind=processorLabels[s?.expression_processor]||s?.expression_device
 const device=expression==='ready'&&kind?' · '+kind:''
 const model=expression==='ready'||expression==='loading'?'FMAE ViT-Large'+device:
  ['missing','error'].includes(expression)?'MobileFaceNet · fallback':'MobileFaceNet'
 const notice=!hasVideo?'Select Camera or a video file to see facial expressions.':
  vision==='off'?'Turn on Face & body tracking in Model setup.':
  ['missing','error'].includes(vision)?'Check Face & body tracking in Model setup.':''
 $('expressionStatus').hidden=!!notice
 setText('expressionModel',notice?'':model)
 $('expressionModel').title=!notice&&expression==='ready'?s?.expression_device_name||'':''
 $('expressionNotice').hidden=!notice
 $('expressionScores').hidden=!!notice
 setText('expressionNotice',notice)
 let measured=false
 for(const {key,bar,value,row} of expressionMeters){
  const n=notice?null:final?s.metrics?.[key]?.mean:s?.video?.scores?.[key]
  const valid=Number.isFinite(n)&&n>=0&&n<=1
  const category=key!=='facial_tension'
  if(valid&&category)measured=true
  const text=valid?pct(n):'—'
  if(value.textContent!==text){
   row.classList.toggle('unmeasured',!valid)
   value.textContent=text
   bar.style.width=valid?text:'0%'
  }
  row.classList.toggle('majority',category&&valid&&n>.5)
 }
 setText('estimateLabel',notice?'':final?(measured?'Session mean':'No scores'):
  !s?'Standby':loading?'Loading':measured?'Live':s.video?.quality==='ready'?'Analyzing':'Waiting for face')
 $('expressionPractice').hidden=!!s
 if(!s)setText('expressionPractice',$('practice').checked?'Review practice labels':'Compare stress and other labels')
}
// Read a theme color. The fallback covers environments without computed styles.
function cssVar(name,fallback){
 try{return getComputedStyle(document.documentElement).getPropertyValue(name).trim()||fallback}catch{return fallback}
}
function wave(levels=[]){
 const ctx=$('wave').getContext('2d');ctx.clearRect(0,0,760,76)
 const on=cssVar('--wave-on','#0071e3'),off=cssVar('--wave-off','#e2e2e7')
 for(let i=0;i<126;i++){
  let n=levels[levels.length-126+i]||0
  let h=3+Math.round(32*n)
  ctx.fillStyle=n?on:off;ctx.fillRect(6*i+2,38-h,3,h*2)
 }
}
const themes={auto:['light','Appearance: automatic'],light:['dark','Appearance: light'],dark:['auto','Appearance: dark']}
let theme='auto'
function applyTheme(t){
 theme=themes[t]?t:'auto'
 if(document.documentElement)document.documentElement.dataset.theme=theme
 const b=$('theme');b.title=themes[theme][1];b.setAttribute('aria-label',themes[theme][1])
 b.innerHTML='<i>'+glyph(theme==='auto'?'auto':theme==='light'?'sun':'moon')+'</i>'
 wave(last.wave)
}
const processorLabels={auto:'GPU · Auto',integrated:'Integrated GPU',discrete:'Discrete GPU',cpu:'CPU'}
function displayProcessor(){
 const label=processorLabels[info.processor]
 setText('processorLabel',label)
 const unavailable=['integrated','discrete'].includes(info.processor)&&!info.graphics.some(g=>g.kind===info.processor)
 const description='Graphics processor · '+(info.processor==='auto'?'Automatic':label)+
  (unavailable?' unavailable. FMAE will use the CPU.':'')
 $('processor').title=description
 $('processor').classList.toggle('unavailable',unavailable)
 $('processor').setAttribute('aria-label',description)
}
function chooseProcessor(){
 const names=kind=>info.graphics.filter(g=>g.kind===kind).map(g=>g.name).join(', ')
 const order=names('discrete')&&names('integrated')?'Try the discrete GPU first, then the integrated GPU.':
  info.graphics.length?'Use the available GPU when supported.':'Use the CPU for expression analysis.'
 const options=[
  ['auto','Automatic',order],
  ['integrated','Integrated GPU',names('integrated')],
  ['discrete','Discrete GPU',names('discrete')],
  ['cpu','CPU only','Run analysis without GPU acceleration.']
 ]
 const rows=options.map(([value,title,detail])=>
  '<label><input type="radio" name="processor" value="'+value+'" required'+
  (info.processor===value?' checked':'')+(detail?'':' disabled')+'><span>'+title+
  '<small>'+esc(detail||'Unavailable on this system')+'</small></span></label>').join('')
 const hint=info.forceCpu?'LIE2ME_FMAE_CPU is forcing expression analysis to use the CPU.':
  'FMAE and audio transcription use the selected GPU when supported. Each falls back to the CPU if needed.'
 dialog('Graphics processor','<div class="processorOptions" role="radiogroup" aria-label="Graphics processor">'+rows+
  '</div><p class="processorHint">'+hint+' Changes apply to the next session.</p>','Save',async()=>{
  const selected=$('form').querySelector('[name="processor"]:checked:enabled')
  if(!selected)throw Error('Choose an available processor.')
  const result=await call('processor',{processor:selected.value})
  info.processor=result.processor
  displayProcessor()
  toast('Graphics processor saved for the next session.')
 })
}
on('processor',chooseProcessor)
on('theme',async()=>{applyTheme(themes[theme][0]);await call('theme',{theme})})
try{window.matchMedia('(prefers-color-scheme: dark)').addEventListener('change',()=>wave(last.wave))}catch{}
wave()
function statuses(s){
 let a=active(),d=done()
 setText('title',d?'Session summary':mode==='file'?'File analysis':'Live analysis')
 const recovering=s.replay?.status==='running'
 const left=recovering?s.replay.remaining_seconds:null
 $('stop').hidden=!a;$('stop').disabled=phase==='finishing'&&!recovering
 setText('stop',recovering?'Cancel recovery':'End session')
 $('sessionOptions').hidden=a||d||mode==='camera'
 renderGame(s)
 $('phase').title=recovering?'Reprocessing the file to recover missed frames':''
 for(const id of ['select','start','modes'])$(id).hidden=a||d
 $('export').hidden=$('reset').hidden=!d
 $('summary').hidden=$('detail').hidden=!d
 $('playing').hidden=!(a||d)
 $('fileRow').hidden=a||d||mode!=='file';$('devices').hidden=a||d||mode==='file'
 $('practice').disabled=phase!=='idle'||requesting;$('erase').disabled=a||!ref?.total
 $('addNote').disabled=phase==='idle'||phase==='starting'
 $('freeze').disabled=!s.reference_enabled||s.duration<7.95||!!s.expired?.length
 const label={starting:'Loading',running:'Live',done:'Complete',finishing:'Finishing',failed:'Failed',idle:'Standby'}
 setText('phase',recovering?'Recovering '+pct(s.replay.progress)+(left>0?' · '+(left<90?'about '+Math.max(5,5*Math.round(left/5))+' s':'about '+Math.round(left/60)+' min')+' left':''):label[phase])
 $('phase').className=phase==='running'?'live':phase
 setText('measureLabel',d?'Session mean':'Live intensity')
 setText('time',time(s.duration||0))
 $('progress').style.width=(s.total?Math.min(100,100*s.duration/s.total):0)+'%'
 setText('sourceName',s.name||'')
 setText('fps',s.frames?d?s.frames+' frames':s.fps.toFixed(1)+' tracked FPS'+(s.current_fps?' · '+s.current_fps.toFixed(1)+' input':''):'')
 modelControls.setSession(a||requesting)
}
function drawOverlay(v){
 const svg=$('overlay'),img=$('image')
 if(svg.firstChild)svg.replaceChildren()
 if(!overlay||!img.naturalWidth)return
 let w=$('stage').clientWidth,h=$('stage').clientHeight,scale=Math.min(w/img.naturalWidth,h/img.naturalHeight)
 svg.style.width=(scale*img.naturalWidth)+'px';svg.style.height=(scale*img.naturalHeight)+'px'
 for(const [name,points] of Object.entries(v.overlay||{})){
  const path=document.createElementNS('http://www.w3.org/2000/svg','polyline')
  path.setAttribute('points',points.map(([x,y])=>[1000*x,1000*y].join(',')).join(' '))
  path.setAttribute('fill','none');path.setAttribute('stroke',name==='lips'?'#ffd60a':'#64d2ff')
  path.setAttribute('stroke-width',name==='lips'?2:1.4);path.setAttribute('vector-effect','non-scaling-stroke')
  svg.append(path)
 }
}
$('image').onload=()=>drawOverlay(last.video||{})
new ResizeObserver(()=>drawOverlay(last.video||{})).observe($('stage'))
on('mesh',()=>{overlay=!overlay;$('mesh').setAttribute('aria-pressed',overlay);drawOverlay(last.video||{})})
function line(t,title){return '<div class="line"><time>'+time(t)+'</time><span>'+esc(title)+'</span></div>'}
function inputFailure(s,video){
 const failed=s.errors?.some(e=>e.startsWith(video?'Video input failed':'Audio input failed'))
 if(!failed)return ''
 if(!s.live)return video?'Video input failed':'Audio input failed'
 return video?'Camera input failed':'Microphone input failed'
}
function update(s){
 const captionsChanged=Array.isArray(s.captions),activityChanged=Array.isArray(s.events)
 const audioChanged=s.audio_seconds!==last.audio_seconds||s.wave?.length!==last.wave?.length
 if(!captionsChanged)s.captions=last.captions||[]
 if(!activityChanged){s.events=last.events||[];s.notes=last.notes||[]}
 last=s;phase=s.phase;statuses(s)
 const v=s.video||{},a=s.audio||{},d=done()
 const hasVideo=s.kinds.includes('video')
 $('imagery').hidden=!s.seq||!!s.expired?.includes('video');$('mesh').hidden=!hasVideo
 if(s.image){$('image').src='data:image/jpeg;base64,'+s.image;delete s.image;seq=s.seq}
 if(!hasVideo&&(audioChanged||d))portrait(true,s.wave)
 setText('quality',inputFailure(s,hasVideo)||(hasVideo?(v.quality==='ready'?'Face tracked':v.quality||'Waiting for video'):(a.active?'Sound detected':'Audio only')))
 setText('faceStatus',d?'Coverage '+ratio(s.face_frames,s.models.vision==='ready'?s.frames:0):v.face?'Tracked':hasVideo?'No track':'No video')
 setText('bodyStatus',d?'Coverage '+ratio(s.pose_frames,s.models.vision==='ready'?s.frames:0):v.camera_compensated?'Pan corrected':v.camera_motion?'Camera motion':v.pose?'Tracked':v.pose_fresh===false?'Sampling':hasVideo?'No track':'No video')
 for(const k of [...face,...body]){
  const n=d?s.metrics[k]?.mean:v.scores?.[k]
  setText('val'+k,pct(n));$('bar'+k).style.width=((n||0)*100)+'%'
 }
 const pitch=d?s.metrics.pitch_hz?.mean:a.pitch_hz,db=d?s.metrics.rms_dbfs?.mean:a.rms_dbfs
 setText('pitch',pitch?Math.round(pitch)+' Hz':'')
 setText('db',(db==null?'—':db.toFixed(1))+' dBFS')
 if(audioChanged||d)wave(s.wave)
 $('audioTag').title=s.audio_device?'Audio transcription · '+s.audio_device:''
 renderExpressions(s,hasVideo,d)
 const pm=practiceRows(s)
 if($('practiceMatch').innerHTML!==pm)$('practiceMatch').innerHTML=pm
 for(const k of ['audio','lips']){
  if(!captionsChanged&&!d&&s.caption_counts?.[k])continue
  const entries=s.captions.filter(c=>c.source===k)
  const tag=s.models[k]
  let empty=tag==='ready'?d?'No captions decoded':k==='lips'?s.lip_status||'Gathering video':'Listening for speech':tag==='off'?'Track off':'Model '+tag
  const count=s.caption_counts?.[k]??entries.length
  const html=entries.map(captionLine).join('')||esc(empty)
  showPages(k,Math.max(0,count-entries.length),count,d)
  if($(k).innerHTML!==html){$(k).innerHTML=html;$(k).scrollTop=$(k).scrollHeight}
 }
 if(captionsChanged&&typeof requestAnimationFrame==='function'&&s.replay?.status!=='complete'){
  const ids=s.captions.map(c=>c.id).filter(id=>id&&id>lastPaintId)
  if(ids.length){
   lastPaintId=Math.max(...ids)
   const session=sessionNumber
   requestAnimationFrame(()=>requestAnimationFrame(async()=>{
    if(session!==sessionNumber)return
    if(done()){
     try{
      const shown=await call('paint',{seen:ids,painted:Date.now()})
      if(session===sessionNumber&&done()&&$('paintStats'))$('paintStats').innerHTML=displayTable(shown)
     }catch{} // Display diagnostics are optional.
    }else{painted.push(...ids);paintTime=Date.now()}
   }))
  }
 }
 if(activityChanged||d){
  const events=[...s.events,...s.notes].sort((a,b)=>b.t-a.t)
  $('events').innerHTML=events.map(e=>line(e.t,e.label||e.text)).join('')||'<span class="minor">'+(d?'No events recorded.':'Brief movements and notes will appear here.')+'</span>'
 }
 const issues=[...s.errors,...s.warnings]
 $('issue').hidden=!issues.length;setText('issue',issues.join('  '))
 if(s.reference_enabled){
  setText('practiceState',d?'Comparison was on for this session. Choose New session to set up the next comparison.':'Personal comparison enabled for this session. Only saved windows persist.')
  $('sessionMatches').hidden=false
  const table=matchHTML(s.neighbors)
  if($('matches').innerHTML!==table)$('matches').innerHTML=$('matchBody').innerHTML=table
 }else if(active())setText('practiceState','Comparison is off. End this session to enable comparison for the next one.')
 else if(d)setText('practiceState','Comparison was off for this session. Choose New session to set up the next comparison.')
 if(d){
  const totals={duration:time(s.duration),frames:s.frames||'—',lips:ratio(s.lip_frames,s.models.vision==='ready'?s.frames:0),sound:ratio(s.active_seconds,s.audio_seconds)}
  for(const tile of $('summary').children)tile.querySelector('b').textContent=totals[tile.dataset.card]
  const rows=Object.entries(measures).filter(([key])=>s.metrics[key]).map(([key,name])=>{
   const m=s.metrics[key];return [name,pct(m.mean),pct(m.max),m.samples]})
  $('detailBody').innerHTML='<h2>Session measurements</h2><p>Fast facial motion could be assessed in '+ratio(s.rapid_frames,s.models.vision==='ready'?s.frames:0)+' of processed frames. Skipped '+s.dropped.video+' video frames, '+s.dropped.lips+' visual overflow periods and '+s.dropped.audio+' audio segments.</p>'+(rows.length?table(['Activity','Mean','Peak','Samples'],rows):'')+'<p class="minor">The full export includes every caption, recorded event and one-second measurement summary.</p>'
  if(s.observed_seconds){
   const o=s.observed_seconds, regions={face:'Face',eye_ok:'Eyes',lip_ok:'Mouth',wrist_visible:'Wrist',torso_visible:'Torso',rapid_ok:'Rapid movement',camera_motion:'Camera or scene motion',camera_compensated:'Pan corrected'}
   if(hasVideo&&s.models.vision==='ready')$('detailBody').innerHTML+='<h2>Time observed</h2>'+table(['Region','Seconds','Share of session'],Object.entries(regions).map(([k,label])=>[label,(o[k]||0).toFixed(2),ratio(o[k],s.duration)]))
  }
  if(s.replay)$('detailBody').innerHTML+='<p>Recovery '+esc(s.replay.status)+' · First pass skipped '+s.replay.dropped.video+' tracking frames.</p>'
  const skips=Object.entries(s.skip_counts||{})
  if(skips.length)$('detailBody').innerHTML+='<h2>Gaps and rejected input</h2>'+table(['Reason','Occurrences'],skips)
  if(s.finish_seconds!=null)$('detailBody').innerHTML+='<p>Finalization took '+s.finish_seconds.toFixed(2)+' seconds.</p>'
  $('detailBody').innerHTML+='<div id="paintStats">'+displayTable(s.display_latency_seconds)+'</div>'
  const lag=Object.entries(s.caption_latency_seconds||{})
  if(lag.length)$('detailBody').innerHTML+='<h2>Decoder delay</h2>'+table(['Track','Segments','Median after end','95th percentile after end','Median from start'],lag.map(([k,v])=>[k,v.segments,v.lag_after_end.p50+' s',v.lag_after_end.p95+' s',v.delay_from_start.p50+' s']))
 }
}
function displayTable(values){
 const shown=Object.entries(values||{})
 return shown.length?'<h2>Live display delay</h2>'+table(['Track','Observed','Median after end','95th percentile after end'],shown.map(([k,v])=>[k,v.segments,v.lag_after_end.p50+' s',v.lag_after_end.p95+' s'])):''
}
let painted=[],paintTime=null,lastPaintId=0,sessionNumber=0
const offsets={lips:0,audio:0}
function captionLine(c){
 const label=[c.provisional?'Draft':'',c.limited_tracking?'Limited tracking':''].filter(Boolean).join(' · ')
 return label?'<div class="line draft"><time>'+time(c.start)+'</time><span><em>'+label+'</em>'+esc(c.text)+'</span></div>':line(c.start,c.text)
}
function showPages(k,start,count,finished){
 const end=start===0&&count%60?count%60:Math.min(start+60,count)
 offsets[k]={start,end}
 $(k+'Pages').hidden=!finished||count<=60
 $(k+'Earlier').disabled=start===0
 $(k+'Later').disabled=end>=count
 $(k+'Range').textContent=(start+1)+'–'+end+' of '+count
}
for(const k of ['lips','audio'])for(const [label,step] of [['Earlier',-60],['Later',60]]){
 on(k+label,async()=>{
  const pos=offsets[k]
  const start=step<0?Math.max(0,pos.start-60):pos.end
  const size=step<0?pos.start-start:60
  const page=await call('captions',{source:k,start,size})
  if(!done())return
  $(k).innerHTML=page.rows.map(captionLine).join('')
  $(k).scrollTop=0
  showPages(k,start,page.total,true)
 })
}
async function poll(){
 try{
 const revision=gameRevision
 const s=await call('poll',{seq,seen:painted.splice(0),painted:paintTime,
  compact:true,preview:!$('monitor').hidden,revision:last.revision??-1,
  activity_revision:last.activity_revision??-1})
 if(s.phase==='idle')return
 // A poll can have been queued before recalibration.
 if(revision!==gameRevision){delete s.game_enabled;delete s.game}
 update(s)
 if(info.smoke)await checkSmoke(s)
 if(active())timer=setTimeout(poll,75)
 }catch(e){toast(e.message);if(active()){renderGame();timer=setTimeout(poll,1000)}}
}
on('start',async()=>{
 if(requesting||active()||!modelControls||modelControls.busy())return
 requesting=true;modelControls.setSession(true);$('game').disabled=$('practice').disabled=true
 try{
 if(mode==='file'&&!file){select(await call('file'));if(!file)return}
 const camera=['both','camera'].includes(mode)?$('camera').value:null
 if(camera==='')throw Error('Connect a camera and refresh devices, or select Mic or File.')
 const mic=['both','mic'].includes(mode)?$('mic').value:null
 if(mic==='')throw Error('Connect a microphone and refresh devices, or select Camera or File.')
 const tracks=['Video','Audio'].filter(k=>$('with'+k).checked).map(k=>k.toLowerCase())
 const enabled=modelControls.enabled()
 sessionNumber++;painted=[];lastPaintId=0;ending=gameBusy=false
 await call('start',{mode,camera,mic,tracks,enabled,practice:$('practice').checked,
  game:$('game').checked,english:$('english').checked,repair:$('repair').checked})
 seq=-1;phase='starting';statuses({})
 if(info.smoke)smokeLoading=gaugeVisible()&&$('game').disabled&&$('processor').disabled
 clearTimeout(timer);await poll()
 }finally{
  requesting=false;modelControls.setSession(active())
  if(phase==='idle'){$('practice').disabled=false;renderGame()}
 }
})
on('stop',async()=>{
 ending=true;gameRevision++;renderGame()
 try{await call('stop');$('stop').disabled=true}
 catch(e){ending=false;renderGame();throw e}
})
on('reset',async()=>{
 clearTimeout(timer);await call('reset')
 $('practice').checked=false
 sessionNumber++;phase='idle';seq=-1;last={};ending=gameBusy=false;statuses({})
 $('audioTag').title=''
 $('image').removeAttribute('src')
 $('issue').hidden=$('saved').hidden=$('imagery').hidden=$('sessionMatches').hidden=true
 $('matches').innerHTML=''
 $('practiceState').textContent='Off by default. Only labeled feature summaries are stored locally.'
 $('meters').innerHTML=group('face','Facial expression',face)+group('body','Body language',body)
 $('pitch').textContent='';$('db').textContent='— dBFS';wave()
 for(const k of ['lips','audio'])$(k+'Pages').hidden=true
 $('practiceMatch').replaceChildren()
 $('events').innerHTML='<span class="minor">Brief movements and notes will appear here.</span>'
 $('audio').textContent='Waiting for sound';$('lips').textContent='Waiting for visible speech'
 pick(mode)
})
on('export',async()=>{
 const {folder}=await call('export');$('folder').textContent='Saved to '+folder;$('saved').hidden=false
})
on('show',async()=>call('show'))
function table(head,rows){return '<table><thead><tr>'+head.map(h=>'<th>'+esc(h)+'</th>').join('')+'</tr></thead><tbody>'+rows.map(row=>'<tr>'+row.map(v=>'<td>'+esc(v)+'</td>').join('')+'</tr>').join('')+'</tbody></table>'}
function matchHTML(m){
 let h='<h2>Labels on similar practice examples</h2><p class="minor">Last 8 seconds. These results cannot determine feelings or truthfulness.</p>'
 if(!Object.keys(m).length)return h+'<p>Waiting for a full window of steady measurements.</p>'
 return h+table(['Label','Yes / nearby','Share','Held-out BA'],Object.entries(labels).map(([k,name])=>{
 let r=m[k];return [name,r.status==='ready'?r.k?r.yes+' / '+r.k:'Combined cues':({insufficient:'Need more labels',incompatible:'Different inputs',out_of_range:'Outside range',warming_up:'Learning this session',waiting:'Need a steady face'})[r.status],r.percent==null?'—':Math.round(r.percent)+'%',pct(r.balanced_accuracy)]}))
}
async function changeGame(action){
 if(phase==='idle'){renderGame();return}
 if(phase!=='running'||ending||gameBusy)return
 const session=sessionNumber,enabled=$('game').checked
 gameBusy=true;gameRevision++;renderGame()
 try{
  if(action==='game')await call('game',{enabled})
  else{await call('calibrate');if(session===sessionNumber&&!done())toast('Starting a fresh baseline')}
 }catch(e){
  if(session===sessionNumber){
   if(action==='game')$('game').checked=!enabled
   toast(e.message)
  }
 }finally{
  if(session===sessionNumber){gameBusy=false;gameRevision++;renderGame()}
 }
}
for(const id of ['meterPractice','expressionPractice'])on(id,()=>{tab('lab');if(!active())$('practice').focus()})
$('practice').addEventListener('change',()=>{
 if(phase!=='idle')return
 setText('practiceState',$('practice').checked?'Comparison enabled. Start a session and label a window after eight steady seconds.':'Off by default. Only labeled feature summaries are stored locally.')
 setText('expressionPractice',$('practice').checked?'Review practice labels':'Compare stress and other labels')
 renderGame()
})
function ordinal(value){
 const n=Math.round(value),mod=n%100
 return n+(mod>=11&&mod<=13?'th':({1:'st',2:'nd',3:'rd'}[n%10]||'th'))
}
function renderGame(s={}){
 clearTimeout(gameExpiry)
 const panel=$('gamePanel'),toggle=$('game'),live=phase==='running'&&!ending
 if(live&&!gameBusy&&typeof s.game_enabled==='boolean')toggle.checked=s.game_enabled
 const enabled=toggle.checked,video=s.kinds?.includes('video')
 panel.hidden=done()
 panel.classList.toggle('off',!enabled)
 toggle.disabled=gameBusy||ending||(phase!=='idle'&&!live)||(phase==='idle'&&requesting)
 setText('gameState',enabled?'On':'Off')
 $('calibrate').hidden=!live||!enabled
 $('calibrate').disabled=!live||!enabled||gameBusy
 let game=null,note=''
 if(done()||ending||phase==='finishing')note='Session ended'
 else if(gameBusy)note='Updating meter…'
 else if(!enabled)note='Switch on to start a fresh baseline.'
 else if(phase==='idle'){
  if((mode==='both'||mode==='camera')&&!$('camera').value)note='No camera found. Connect one or select Mic or File.'
  else if(!videoSelected())note='Start a session. Speak naturally for 10 seconds.'
  else note='Start a session. Keep one face in view for 10 seconds.'
 }else if(phase==='starting')note='Loading session…'
 else if(inputFailure(s,video))note=inputFailure(s,video)+'. Check the input and start a new session.'
 else if(s.expired?.includes(video?'video':'audio'))note=video?'Waiting for fresh video':'Waiting for fresh audio'
 else if(video&&s.models?.vision==='error')note='Face tracking failed. Check Model setup.'
 else if(video&&s.models?.vision==='missing')note='Face tracking models missing. Check Model setup.'
 else if(video&&s.models?.vision==='off')note='Enable face tracking or select audio only.'
 else if(s.game_enabled&&s.game){
  game=s.game
  note=game.status==='Calibrating'?'Calibrating · '+game.calibrated_seconds.toFixed(1)+' / 10 s':game.status
 }
 // Never turn unavailable data into a measured zero. Clear the reading if
 // the session clock advances without new observations or polling stalls.
 const fresh=Number.isFinite(game?.t)&&s.duration>=game.t-.002&&s.duration-game.t<=1.01
 const scored=fresh&&Number.isFinite(game?.change_percentile)
 const match=scored&&s.reference_enabled&&Number.isFinite(game.scripted_match?.percent)
 const rank=scored?Math.min(100,Math.max(0,match?game.scripted_match.percent:game.change_percentile)):0
 panel.classList.toggle('scoring',scored)
 const metric=match?'Scripted lie match':'Baseline change'
 const value=!scored?'—':match?Math.round(rank)+'% match':ordinal(rank)+' percentile'
 setText('meterMetric',metric)
 setText('lie',value)
 const meter=$('meterReading')
 if(scored){
  meter.setAttribute('role','meter')
  meter.setAttribute('aria-label',metric)
  meter.setAttribute('aria-valuenow',rank.toFixed(1))
  meter.setAttribute('aria-valuetext',value)
 }else for(const key of ['role','aria-label','aria-valuenow','aria-valuetext'])meter.removeAttribute(key)
 const arc=rank.toFixed(1)+' 100'
 if($('lieArc').getAttribute('stroke-dasharray')!==arc){
  $('lieArc').setAttribute('stroke-dasharray',arc)
  $('needle').style.transform='rotate('+rank*1.8+'deg)'
 }
 $('meterPractice').hidden=!enabled||(!scored&&phase!=='idle')
 const configured=s.reference_enabled||(phase==='idle'&&$('practice').checked)
 const profile=s.neighbors?.scripted_false
 const hint=scored&&configured&&!match&&({
  insufficient:'Add practice labels',incompatible:'Check practice inputs',out_of_range:'Check practice range',
  ready:'Review practice results',warming_up:'Learning this session'
 })[profile?.status]
 setText('meterPractice',hint||(configured?'Practice details':live?'Practice requirements':'Set up scripted comparison'))
 if(scored){
  note=match?'Learned from '+game.scripted_match.windows+' practice windows':
   game.cues+' calibrated '+(game.cues===1?'cue':'cues')+' · '+game.baseline_samples+' baseline samples'
  gameExpiry=setTimeout(()=>renderGame(),1500)
 }else if(game?.change_percentile!=null)note='Waiting for fresh signals'
 setText('lieNote',note||'Waiting for usable signals')
 renderChannels(scored?game.channels:null)
 $('gameSources').hidden=!scored||(!match&&!game.contributing?.length)
 setText('gameSources',!scored?'':match?'Baseline change · '+ordinal(game.change_percentile)+' percentile':
  game.contributing?.length?'Using '+game.contributing.join(' · '):'')
 $('gameChanges').hidden=!scored
 setText('gameChanges',!scored?'':match?'Right on '+pct(game.scripted_match.balanced_accuracy)+' of answers in held-out sessions':
  game.changes?.length?'Most changed · '+game.changes.join(' · '):'Near your usual range')
}
function renderChannels(channels){
 $('gameChannels').hidden=!channels?.length
 for(const {name,row,value,bar} of channelMeters){
  const rank=channels?.find(c=>c.name===name)?.percentile
  const valid=Number.isFinite(rank)
  row.classList.toggle('unmeasured',!valid)
  row.title=valid?name+' · '+ordinal(rank)+' percentile':name+' · no usable signal'
  value.textContent=valid?Math.round(rank):'—'
  bar.style.width=valid?rank+'%':'0%'
 }
}
const matchStatus={insufficient:'Need labels',incompatible:'Other inputs',out_of_range:'Unfamiliar',warming_up:'Learning session',waiting:'Need steady face'}
function practiceRows(s){
 if(!s.reference_enabled)return '<p class="minor">Stress comparison is off. Set it up in Practice lab.</p>'
 const m=s.neighbors||{}
 if(!Object.keys(m).length)return '<p class="minor">Practice match needs eight steady seconds of input.</p>'
 const visible=Object.keys(labels).filter(k=>m[k]&&(k==='stressed'||m[k].status!=='insufficient'||ref?.metrics[k]?.yes||ref?.metrics[k]?.no))
 return '<p class="minor">'+(done()?'Final practice match':'Practice match')+' · Share of similar examples labeled yes</p>'+visible.map(k=>{
  const r=m[k]||{},ready=r.status==='ready'
  const value=ready?Math.round(r.percent)+'%':matchStatus[r.status]||'—'
  const tested=r.balanced_accuracy==null?'':'tested '+pct(r.balanced_accuracy)
  return '<div class="match"><span>'+esc(labels[k])+'</span><span class="minor">'+esc(tested)+'</span><b>'+esc(value)+'</b></div>'
 }).join('')
}
function renderRef(data){
 ref=data;$('totals').textContent=ref.total+' labeled windows across '+ref.sessions+' sessions.'
 $('refs').innerHTML=table(['Label','Yes','No','Sessions','BA'],Object.entries(labels).map(([k,name])=>{let a=ref.metrics[k];return [name,a.yes,a.no,a.sessions,pct(a.balanced_accuracy)]}))
 const scripted=ref.metrics.scripted_false,checks=scripted?.validation
 const notice=$('scriptCheck')
 notice.hidden=!scripted
 if(checks){
  const state=scripted.match_available?'Scripted lie match available for comparable new sessions.':'The saved answers cannot be told apart reliably yet. The meter will show baseline change.'
  notice.textContent=state+' On held-out sessions, '+checks.fp+' of '+(checks.fp+checks.tn)+' true statements matched the false label and '+checks.fn+' of '+(checks.fn+checks.tp)+' false statements matched the true label.'+(checks.ties?' Ties counted as true · '+checks.ties+'.':'')
 }else if(scripted){
  notice.textContent='For scripted lie matching, collect at least 6 examples of each answer across 3 sessions. Include both answers in at least 2 sessions each.'
 }
 $('erase').disabled=!ref.total||active()
}
function dialog(title,html,ok,fn){
 $('cancel').hidden=!fn // A notice has nothing to cancel.
 $('dialogTitle').textContent=title;$('fields').innerHTML=html;$('confirm').textContent=ok
 $('form').onsubmit=async e=>{
  e.preventDefault();$('confirm').disabled=true
  try{await fn?.();$('dialog').close()}catch(err){$('dialogTitle').textContent=err.message}finally{$('confirm').disabled=false}
 }
 $('dialog').showModal()
}
on('cancel',()=>$('dialog').close())
on('addNote',()=>dialog('Add session note','<textarea id="note" placeholder="Describe what happened…" required maxlength="300" autofocus></textarea>','Add note',async()=>{await call('note',{text:$('note').value});if(done())await poll()}))
on('erase',()=>dialog('Delete all saved examples?','<p>This removes the current practice profile from this computer. Existing exports are unchanged.</p>','Delete',async()=>{renderRef(await call('erase'));toast('Saved practice examples deleted')}))
on('freeze',async()=>{
 const f=await call('freeze')
 const fields=Object.entries(labels).map(([k,name])=>'<label class="field">'+name+'<select id="ref'+k+'"><option value="">Skip</option><option value="yes">Yes</option><option value="no">No</option></select></label>').join('')
 dialog('Window ending at '+time(f.end),fields,'Save example',async()=>{
 const l={};for(let k in labels){const v=$('ref'+k).value;if(v)l[k]=v==='yes'}
 if(!Object.keys(l).length)throw Error('Choose at least one label.')
 await call('save',{labels:l});renderRef(await call('refs'));toast('Practice window saved')
 })
})
// Verify the real standby and running views on normal poll updates. The
// offscreen browser can throttle interval timers during short recordings.
let smokeLoading=false,smokeLive=false
const standbyChecks={processorDialog:false,processorOptions:false,processorAvailability:false,cameraAndMic:false,
 camera:false,videoHidesMask:false,microphone:false,standbyGauge:false,standbyControls:false,standbyReading:false}
const liveChecks={running:false,controls:false,layout:false,meter:false,expressions:false}
function gaugeVisible(){
 const gauge=document.querySelector('#gamePanel .gauge')
 return !$('gamePanel').hidden&&gauge.getBoundingClientRect().width>0&&
  getComputedStyle(gauge).visibility==='visible'&&$('game').checked
}
// Exercise the standby UI without opening devices. Restore the test file
// before starting playback, including when a visibility check fails.
function smokePreview(){
 const initial=mode,mask=$('standbyMask'),video=$('imagery'),wasHidden=video.hidden
 const shown=()=>mask.getBoundingClientRect().height>0
 try{
  pick('both')
  standbyChecks.cameraAndMic=shown()&&$('portrait').hidden
  pick('camera')
  standbyChecks.camera=shown()
  video.hidden=false
  standbyChecks.videoHidesMask=!shown()
  video.hidden=true
  pick('mic')
  standbyChecks.microphone=!shown()&&!$('portrait').hidden
 }finally{video.hidden=wasHidden;pick(initial)}
}
function smokeLayout(){
 const card=$('gamePanel'), home=card.parentElement
 const column=home.dataset.lane==='left'?'right':'left'
 $('arrange').click()
 const menu=card.querySelector('.cardTools select')
 menu.value=column
 menu.dispatchEvent(new Event('change'))
 const moved=!$('layoutBar').hidden && card.parentElement.dataset.lane===column && gaugeVisible()
 $('cancelLayout').click()
 return moved && $('layoutBar').hidden && card.parentElement===home && $('gamePanel')===card
}
function smokeExpressions(s){
 const video={scores:{expression_joy:0,expression_sadness:.74,expression_neutral:.26,facial_tension:.34}}
 const models={vision:'ready',expression:'ready'}
 const model=$('expressionModel')
 try{
  if($('model-expression')?.textContent!=='FMAE ViT-Large')return false
  renderExpressions({models:{vision:'loading',expression:'loading'}},true,false)
  if(model.textContent!=='FMAE ViT-Large'||$('estimateLabel').textContent!=='Loading')return false
  renderExpressions({video,models,expression_device:'GPU'},true,false)
  if(model.textContent!=='FMAE ViT-Large · GPU'||$('expressionStatus').hidden||
     $('expressionRows').children.length!==7||$('valexpression_sadness').textContent!=='74%'||
     $('valexpression_joy').textContent!=='0%'||$('valfacial_tension').textContent!=='34%')return false
  renderExpressions({video:{},models},true,false)
  if(expressionMeters.some(m=>m.value.textContent!=='—'||m.bar.getBoundingClientRect().width!==0))return false
  renderExpressions({video,models,expression_device:'CPU',metrics:{expression_sadness:{mean:.19}}},true,true)
  if(model.textContent!=='FMAE ViT-Large · CPU'||$('valexpression_sadness').textContent!=='19%'||
     $('estimateLabel').textContent!=='Session mean')return false
  renderExpressions({video,models:{vision:'ready',expression:'error'}},true,false)
  if(model.textContent!=='MobileFaceNet · fallback'||$('valexpression_sadness').textContent!=='74%')return false
  renderExpressions({video,models:{vision:'ready',expression:'off'}},true,false)
  if(model.textContent!=='MobileFaceNet')return false
  renderExpressions({video,models},false,false)
  if(!$('expressionScores').hidden||!$('expressionStatus').hidden||$('expressionNotice').hidden)return false
  const html=practiceRows({reference_enabled:true,neighbors:{stressed:{status:'ready',percent:60}}})
  return html.includes('Stressed')&&html.includes('60%')
 }finally{renderExpressions(s,s.kinds.includes('video'),false)}
}
// Runs only in the offscreen file test. Exercise the same live UI code,
// then immediately restore the real session with no synthetic data stored.
function smokeMeter(s){
 const meter=$('meterReading')
 const sample={t:12,change_percentile:100,baseline_samples:50,cues:1,contributing:['Voice pitch'],
  channels:[{name:'Voice',percentile:100}]}
 const state={game_enabled:true,kinds:['audio'],duration:12,game:sample}
 try{
  if($('gameTitle').textContent.trim()!=='Lie Meter Experimental'||!$('practice').disabled)return false
  renderGame(state)
  if($('meterMetric').textContent!=='Baseline change'||$('lie').textContent!=='100th percentile'||
     meter.getAttribute('aria-valuenow')!=='100.0'||$('gameChannels').hidden||
     channelMeters.map(c=>c.value.textContent).join()!=='100,—,—')return false
  renderGame({...state,reference_enabled:true,neighbors:{scripted_false:{status:'insufficient'}}})
  if($('meterPractice').textContent!=='Add practice labels'||$('meterMetric').textContent!=='Baseline change')return false
  sample.scripted_match={percent:81,balanced_accuracy:.75,windows:24}
  renderGame({...state,reference_enabled:true})
  if($('meterMetric').textContent!=='Scripted lie match'||$('lie').textContent!=='81% match'||
     meter.getAttribute('aria-valuetext')!=='81% match'||!$('gameChanges').textContent.startsWith('Right on 75%'))return false
  renderGame({...state,duration:14})
  return $('lie').textContent==='—'&&!meter.hasAttribute('aria-valuenow')&&$('gameSources').hidden&&$('gameChannels').hidden
 }finally{renderGame(s)}
}
async function checkSmoke(s){
 if(!smokeLive&&phase==='running'){
  liveChecks.running=true
  if(gaugeVisible()&&!$('game').disabled&&s.game_enabled===true&&s.game?.status){
   liveChecks.controls=true
   liveChecks.layout=smokeLayout()
   liveChecks.meter=liveChecks.layout&&smokeMeter(s)
   liveChecks.expressions=liveChecks.meter&&smokeExpressions(s)
   smokeLive=liveChecks.expressions
  }
 }
 if(!done())return
 const icon=document.querySelector('.brand img')
 const brandReady=icon?.complete&&icon.naturalWidth>0&&icon.naturalWidth===icon.naturalHeight&&
  icon.getBoundingClientRect().width===32&&icon.getBoundingClientRect().height===32&&
  info.appName?.startsWith('Lie2Me v')&&document.title===info.appName&&$('appName').textContent===info.appName
 const mask=$('standbyMask')
 const checks={brand:!!brandReady,mask:mask.complete&&mask.naturalWidth>0,...standbyChecks,loading:smokeLoading,
  ...liveChecks,completed:phase==='done',summary:!$('summary').hidden,
  game:$('gamePanel').hidden&&$('practice').disabled&&$('lie').textContent==='—',noErrors:s.errors.length===0,
  processor:!$('processor').disabled&&s.processor_preference===info.processor,
  captions:s.captions.every(c=>!c.provisional),media:s.kinds.includes('audio')?s.captions.length>0:
   s.frames>0&&s.models.vision==='ready'&&s.models.expression==='ready'&&!!s.expression_device_name}
 const ok=Object.values(checks).every(Boolean)
 try{await call('smokeReport',{checks,phase,frames:s.frames,models:s.models,device:s.expression_device,errors:s.errors})}
 finally{window.webkit.messageHandlers.lie2me.postMessage(ok?'pass':'fail')}
}
async function init(){
 info=await call('init')
 document.title=info.appName;setText('appName',info.appName)
 applyTheme(info.theme);displayProcessor();device(info.devices);renderRef(info.practice)
 setupCardLayout(info.layout,layout=>call('layout',{layout}),toast)
 $('reportPath').textContent='Report folder  ·  '+info.reports
 modelControls=setupModels(info.modelState,call,()=>{
  if(phase==='idle')renderExpressions(null,videoSelected(),false)
 })
 if(info.file)select(info.file)
 else pick('both')
 if(info.damagedPractice)dialog('Practice examples could not be read','<p>The file was damaged. It is kept in your Lie2Me folder as <b>'+esc(info.damagedPractice)+'</b>, and a new, empty practice profile was started.</p>','OK')
 await poll()
 if(info.smoke){
  // Explicit file-only offscreen integration test. No device sessions can start in this mode.
  // The native bridge can answer before the hidden view has loaded its images
  // and laid out the standby screen. Wait for the page before measuring it.
  if(document.readyState!=='complete')await new Promise(resolve=>window.addEventListener('load',resolve,{once:true}))
  await document.fonts.ready
  $('processor').click()
  const gpuOptions=all('[name="processor"]')
  standbyChecks.processorDialog=$('dialog').open
  standbyChecks.processorOptions=gpuOptions.length===4&&gpuOptions.some(o=>o.checked&&o.value===info.processor)
  standbyChecks.processorAvailability=gpuOptions.every(o=>o.disabled===(!['cpu','auto'].includes(o.value)&&!info.graphics.some(g=>g.kind===o.value)))
  $('cancel').click()
  smokePreview()
  standbyChecks.standbyGauge=gaugeVisible()
  standbyChecks.standbyControls=!$('game').disabled&&!$('practice').disabled
  standbyChecks.standbyReading=$('lie').textContent==='—'
  $('english').checked=true
  $('start').click()
 }
}
init().catch(e=>toast(e.message))
