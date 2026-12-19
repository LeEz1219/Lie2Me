// The face is a local SVG. Only the audio preview needs a canvas.
const portraitDots=new Path2D(),portraitMarks=new Path2D()
for(let x=0;x<=1440;x+=40)for(let y=0;y<=800;y+=40){
 portraitDots.moveTo(x+1.2,y)
 portraitDots.arc(x,y,1.2,0,Math.PI*2)
}
for(let x=80;x<1440;x+=160)for(let y=80;y<=720;y+=160){
 portraitMarks.moveTo(x-5,y);portraitMarks.lineTo(x+5,y)
 portraitMarks.moveTo(x,y-5);portraitMarks.lineTo(x,y+5)
}
function portrait(audio=false,levels=[]){
 const canvas=document.getElementById('portrait')
 if(!audio){canvas.hidden=true;return}
 if(canvas.hidden)canvas.hidden=false
 const ctx=canvas.getContext('2d')
 ctx.clearRect(0,0,1440,800)
 ctx.fillStyle='#80cada38';ctx.fill(portraitDots)
 ctx.strokeStyle='#7acada48';ctx.lineWidth=1;ctx.stroke(portraitMarks)
 ctx.lineWidth=4
 for(let side=0;side<2;side++){
  ctx.beginPath();ctx.strokeStyle=side?'#52c9b6':'#90ead3'
  for(let i=side;i<135;i+=2){
   const x=i*8+184,h=levels.length?(levels[levels.length-135+i]||0)*206:Math.pow(Math.abs(Math.sin(i*.054)),3)*(34+84*Math.pow(Math.sin(i*.51),2))
   ctx.moveTo(x,400-h-3);ctx.lineTo(x,400+h+3)
  }
  ctx.stroke()
 }
}
