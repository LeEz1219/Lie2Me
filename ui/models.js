'use strict'

// Keep the controls mounted so a status refresh never replaces a focused control.
function setupModels(initial,call,onChange) {
 const byId=id=>document.getElementById(id)
 const definitions={
  vision:['Face & body tracking','focus','Tracks faces, facial tension, posture and gestures.'],
  expression:['FMAE ViT-Large','face','Matches seven facial expressions. Switch off to use the faster MobileFaceNet.'],
  audio:['Audio to English','wave','Transcribes or translates speech into English.'],
  lips:['English lip reading','lips','Uses video only. For non-commercial research only.']
 }
 const actions={
  install:['Install','Not installed'],repair:['Repair','Needs repair'],
  update:['Update','Update available'],reinstall:['Reinstall','Installed']
 }
 const rows={}
 let state=initial,session=false,pending=false,cancelling=false,timer,revision=0,error=''
 const busy=()=>state.busy||pending
 const selected=id=>state.items[id].ready&&state.items[id].enabled
 const enabled=()=>Object.keys(rows).filter(id=>selected(id)&&(id!=='expression'||selected('vision')))
 const sizeText=bytes=>{
  const mb=bytes/1e6
  return mb>=1000?(mb/1000).toFixed(2)+'\u00a0GB':(mb<10?mb.toFixed(1):Math.round(mb))+'\u00a0MB'
 }
 const check=byId('checkModels'),cancel=byId('cancelModel'),message=byId('modelMessage')
 const progress=byId('modelProgress'),bar=byId('modelBar'),percent=byId('modelPercent')
 for(const [id,[title,icon,description]] of Object.entries(definitions)){
  if(!initial.items[id])continue
  const row=document.createElement('article')
  row.className='modelRow'
  row.dataset.model=id
  row.innerHTML=`<div class="modelIcon">${glyph(icon)}</div>
   <div class="modelInfo"><h2 id="model-${id}">${title}</h2>
    <p id="about-${id}">${description}</p><div class="modelVersion" id="version-${id}"></div></div>
   <div class="modelState"><i>${glyph('verified')}</i><span></span></div>
   <button class="modelAction button" aria-describedby="version-${id}"></button>
   <label class="modelSwitch"><input type="checkbox" class="model" role="switch" value="${id}"
    aria-labelledby="model-${id}" aria-describedby="about-${id}">
    <span aria-hidden="true"></span><span class="switchTrack" aria-hidden="true"></span></label>`
  byId('modelOptions').append(row)
  const find=selector=>row.querySelector(selector)
  const toggle=find('input'),button=find('button')
  rows[id]={row,button,toggle,title,about:find('.modelInfo p'),setting:toggle.nextElementSibling,
            version:find('.modelVersion'),status:find('.modelState span')}
  toggle.onchange=()=>request('modelToggle',{id,enabled:toggle.checked})
  button.onclick=()=>request('modelAction',{id,action:state.items[id].action})
 }
 check.onclick=()=>request('modelAction',{action:'check'})
 cancel.onclick=()=>request('modelCancel')

 function render(change){
  const job=state.job||{},working=state.busy
  const locked=session||busy()
  byId('start').disabled=locked
  byId('processor').disabled=locked
  byId('modelNotice').hidden=!working
  check.disabled=locked
  cancel.disabled=cancelling
  progress.hidden=!working
  if(working){
   byId('modelActivity').textContent=job.message||'Updating models…'
   bar.value=job.progress||0
   percent.textContent=Math.round(bar.value)+'%'
  }
  const text=session?'End your session to change models.':
   error||job.message||'Choose which models to use in your next session.'
  if(message.textContent!==text)message.textContent=text
  message.classList.toggle('modelError',!session&&!!(error||job.error))
  for(const [id,{row,button,toggle,title,about,setting,version,status}] of Object.entries(rows)){
   const item=state.items[id]
   const [action,label]=actions[item.action]
   const current=item.action==='reinstall'
   const needsTracking=id==='expression'&&!selected('vision')
   const description=needsTracking?'Turn on Face & body tracking to use this expression model.':definitions[id][2]
   if(about.textContent!==description)about.textContent=description
   let name=item.version||item.available
   if(item.action==='update'&&item.available!==name){
    const prefix=name.includes(' · ')?name.slice(0,name.lastIndexOf(' · ')+3):''
    name+=' → '+(item.available.startsWith(prefix)?item.available.slice(prefix.length):item.available)
   }
   let versionText=name+' · '+sizeText(item.size)
   if(item.download_size)versionText+=' on disk · Up to '+sizeText(item.download_size)+' to download'
   if(version.textContent!==versionText)version.textContent=versionText
   if(row.dataset.action!==item.action){
    row.dataset.action=item.action
    status.textContent=label
    button.classList.toggle('primary',!current)
    button.innerHTML='<i>'+glyph(current?'restore':'download')+'</i>'+action
    button.setAttribute('aria-label',action+' '+title)
   }
   button.disabled=locked
   toggle.disabled=locked||!item.ready||needsTracking
   toggle.checked=item.ready&&!needsTracking&&(change?.id===id?change.enabled:item.enabled)
   setting.textContent=toggle.checked?'On':'Off'
  }
 }

 async function request(key,args){
  const poll=key==='modelStatus'
  if(key==='modelCancel'){
   if(!state.busy||cancelling)return
   cancelling=true
  }else if(!poll&&(session||busy()))return
  // A cancellation can overtake a pending poll. Only the newest reply wins.
  const ticket=++revision
  clearTimeout(timer)
  const toggle=key==='modelToggle'?args:null
  const focused=toggle&&document.activeElement===rows[toggle.id].toggle
  if(!poll){
   pending=true
   error=''
   render(toggle)
  }
  try{
   const next=await call(key,args)
   if(ticket!==revision)return
   state=next
   error=''
   if(!state.busy)cancelling=false
  }catch(e){
   if(ticket!==revision)return
   cancelling=false
   error=e.message||'Couldn’t change models. Please try again.'
  }
  pending=false
  render()
  if(!state.busy)onChange?.()
  if(focused&&document.activeElement===document.body)rows[toggle.id].toggle.focus({preventScroll:true})
  schedule()
 }
 function schedule(){
  if(state.busy)timer=setTimeout(()=>request('modelStatus'),error?1200:250)
 }
 render()
 schedule()
 return {busy,enabled,setSession(value){
  if(session===value)return
  session=value
  render()
 }}
}
