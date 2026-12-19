'use strict'

// Keep the original elements alive. Captions, preview, controls and canvases
// can continue to update while the user rearranges the Session tab.
function setupCardLayout(saved, persist, notify) {
 const monitor = document.getElementById('monitor')
 const byId = id => document.getElementById(id)
 const bar = byId('layoutBar'), launch = byId('arrange')
 const labels = {
  feed:'Input preview', captions:'English captions', game:'Lie Meter', estimates:'Expression & practice',
  movement:'Movement', events:'Event log', matches:'Practice matches', details:'Session measurements',
  duration:'Duration', frames:'Frames analyzed', lips:'Usable lip frames', sound:'Sound activity'
 }
 const positions = {left:'Left',right:'Right',bottom:'Full width'}
 const lanes = Object.fromEntries([...monitor.querySelectorAll('[data-lane]')].map(el=>[el.dataset.lane,el]))
 const cards = new Map([...monitor.querySelectorAll('[data-card]')].map(el=>[el.dataset.card,el]))
 const visible = lane => [...lane.children].filter(el=>!el.hidden)
 const snapshot = () => Object.fromEntries(Object.entries(lanes).map(([id,lane])=>
  [id,[...lane.children].map(el=>el.dataset.card)]))
 const defaults = snapshot()
 let before = null, saving = false, drag = null
 const announce = text => { byId('layoutStatus').textContent=text }
 function apply(layout) {
  for(const [key,lane] of Object.entries(lanes))
   for(const id of layout[key]) lane.append(cards.get(id))
  refresh()
 }
 function refresh() {
  for(const [key,lane] of Object.entries(lanes)) {
   const items = visible(lane)
   lane.classList.toggle('empty',items.length===0)
   items.forEach((card,index)=>{
    const controls=card.firstElementChild
    controls.querySelector('[data-step="-1"]').disabled=index===0
    controls.querySelector('[data-step="1"]').disabled=index===items.length-1
    const menu=controls.querySelector('select')
    if(menu && menu.value!==key) menu.value=key
   })
  }
  if(drag && (drag.card.hidden || drag.card.parentElement.hidden)) finishDrag(false)
 }
 function move(card,lane,anchor,focusTarget) {
  lane.insertBefore(card,anchor)
  refresh()
  const list=visible(lane)
  const where=positions[lane.dataset.lane]||'Summary'
  announce(labels[card.dataset.card]+' moved to '+where+', '+(list.indexOf(card)+1)+' of '+list.length)
  if(focusTarget) {
   const focus=focusTarget.disabled ? card.querySelector('button:not(:disabled),select') : focusTarget
   focus?.focus({preventScroll:true})
   card.firstElementChild.scrollIntoView({block:'nearest',inline:'nearest'})
  }
 }
 function step(card,dir,button) {
  if(saving || !before) return
  const lane=card.parentElement, items=visible(lane), next=items[items.indexOf(card)+dir]
  if(next) move(card,lane,dir<0?next:next.nextElementSibling,button)
 }
 for(const [id,card] of cards) {
  const tile=card.parentElement===lanes.summary
  const tools=document.createElement('div')
  tools.className='cardTools'
  const grip=document.createElement('span')
  grip.className='cardGrip'
  grip.title='Drag '+labels[id]
  grip.innerHTML=glyph('grip')
  const name=document.createElement('span')
  name.textContent=labels[id]
  grip.append(name)
  tools.append(grip)
  if(!tile) {
   const menu=document.createElement('select')
   menu.setAttribute('aria-label','Column for '+labels[id])
   menu.title='Move to another column or use the full width'
   for(const [key,label] of Object.entries(positions))menu.add(new Option(label,key))
   menu.addEventListener('change',()=>{
    if(!before || saving) return
    const target=lanes[menu.value]
    move(card,target,null,menu)
   })
   tools.append(menu)
  }
  for(const dir of [-1,1]) {
   const button=document.createElement('button')
   button.type='button'
   const direction=tile?(dir<0?'left':'right'):(dir<0?'up':'down')
   button.dataset.step=dir
   button.title='Move '+labels[id]+' '+direction
   button.setAttribute('aria-label',button.title)
   button.innerHTML=glyph(direction)
   button.addEventListener('click',()=>step(card,dir,button))
   tools.append(button)
  }
  card.prepend(tools)
  grip.addEventListener('pointerdown',event=>beginDrag(event,card,grip))
 }
 // Watch only visibility changes. Polling must not replace controls or restart a drag.
 const observer=new MutationObserver(changes=>{
  if(changes.some(c=>(c.oldValue!==null)!==c.target.hidden)) refresh()
 })
 for(const card of [...cards.values(),lanes.summary])
  observer.observe(card,{attributeFilter:['hidden'],attributeOldValue:true})
 if(saved) apply(saved)
 else refresh()
 function edit(enabled) {
  finishDrag(false)
  before=enabled?snapshot():null
  monitor.classList.toggle('arranging',enabled)
  launch.setAttribute('aria-expanded',String(enabled))
  bar.hidden=!enabled
  launch.disabled=enabled
  if(enabled) {
   refresh()
   byId('saveLayout').focus({preventScroll:true})
  } else launch.focus({preventScroll:true})
 }
 launch.disabled=false
 launch.addEventListener('click',()=>edit(true))
 byId('restoreLayout').addEventListener('click',()=>{
  if(saving) return
  finishDrag(false)
  apply(defaults)
  announce('Default arrangement restored. Save layout to keep it.')
 })
 function cancel() {
  if(!before || saving) return
  apply(before)
  edit(false)
 }
 byId('cancelLayout').addEventListener('click',cancel)
 byId('saveLayout').addEventListener('click',async()=>{
  if(saving || !before) return
  finishDrag(false)
  saving=true
  const layout=snapshot()
  bar.inert=true
  for(const card of cards.values()) card.firstElementChild.inert=true
  try {
   await persist(JSON.stringify(layout)===JSON.stringify(defaults)?null:layout)
   edit(false)
   notify('Layout saved')
  } catch(error) {
   notify('Could not save the layout. '+error.message)
  } finally {
   saving=false
   bar.inert=false
   for(const card of cards.values()) card.firstElementChild.inert=false
  }
 })
 document.addEventListener('keydown',e=>{
  if(e.key==='Escape' && before && !monitor.hidden && !document.querySelector('dialog[open]')) {
   if(drag)finishDrag(false)
   else cancel()
  }
 })
 // Use pointer capture for mouse, touch and pen. A lightweight insertion
 // marker avoids reflowing the video on every pointer move.
 const marker=document.createElement('div'), ghost=document.createElement('div')
 marker.className='dropLine'
 ghost.className='dragLabel'
 function beginDrag(e,card,grip) {
  if(!before || saving || drag || e.button!==0 || !e.isPrimary) return
  e.preventDefault()
  grip.setPointerCapture(e.pointerId)
  drag={card,grip,id:e.pointerId,x:e.clientX,y:e.clientY,tile:card.parentElement===lanes.summary}
  ghost.textContent=labels[card.dataset.card]
  document.body.append(ghost,marker)
  card.classList.add('moving')
  monitor.classList.add('dragging')
  updateTarget()
  drag.tick=requestAnimationFrame(scrollDrag)
 }
 function updateTarget() {
  const {x,y,tile}=drag
  ghost.style.left=Math.max(8,Math.min(x+12,innerWidth-ghost.offsetWidth-8))+'px'
  ghost.style.top=Math.max(8,Math.min(y+12,innerHeight-ghost.offsetHeight-8))+'px'
  const lane=document.elementFromPoint(x,y)?.closest('[data-lane]')
  drag.target?.classList.remove('receiving')
  drag.target=null
  marker.hidden=true
  if(!lane || tile!==(lane===lanes.summary))return
  drag.target=lane
  lane.classList.add('receiving')
  const list=visible(lane)
  drag.anchor=list.find(el=>{
   const box=el.getBoundingClientRect()
   return tile ? y<box.top || (y<=box.bottom && x<box.left+box.width/2) : y<box.top+box.height/2
  })||null
  const rect=(drag.anchor||list.at(-1)||lane).getBoundingClientRect()
  const edge=drag.anchor || !list.length
  Object.assign(marker.style,{
   left:(tile?(edge?rect.left-5:rect.right+1):rect.left)+'px',
   top:(tile?rect.top:(edge?rect.top-5:rect.bottom+1))+'px',
   width:tile?'4px':rect.width+'px',height:tile?rect.height+'px':'4px'
  })
  marker.hidden=false
 }
 function scrollDrag() {
  if(!drag) return
  const top=bar.getBoundingClientRect().bottom+40
  const dy=drag.y<top?-14:drag.y>innerHeight-52?14:0
  if(dy) {
   window.scrollBy(0,dy)
   updateTarget()
  }
  drag.tick=requestAnimationFrame(scrollDrag)
 }
 function finishDrag(commit) {
  if(!drag) return
  const {card,grip,id,tick,target,anchor}=drag
  drag=null
  cancelAnimationFrame(tick)
  if(grip.hasPointerCapture(id)) grip.releasePointerCapture(id)
  marker.remove()
  ghost.remove()
  target?.classList.remove('receiving')
  card.classList.remove('moving')
  monitor.classList.remove('dragging')
  if(commit && target && anchor!==card && !card.hidden) move(card,target,anchor)
 }
 monitor.addEventListener('pointermove',e=>{
  if(drag?.id!==e.pointerId)return
  drag.x=e.clientX
  drag.y=e.clientY
  updateTarget()
 })
 monitor.addEventListener('pointerup',e=>{
  if(drag?.id!==e.pointerId)return
  drag.x=e.clientX
  drag.y=e.clientY
  updateTarget()
  finishDrag(true)
 })
 for(const type of ['pointercancel','lostpointercapture'])
  monitor.addEventListener(type,e=>{if(drag?.id===e.pointerId)finishDrag(false)})
 window.addEventListener('blur',()=>finishDrag(false))
}
