#include "network/PhPanelPage.hpp"

#include "core/PhHtml.hpp"

#include <format>

#include <nlohmann/json.hpp>

namespace {

constexpr const char *kStyle = R"CSS(
*{box-sizing:border-box}
html,body{margin:0;height:100%;background:#0b0c0e;color:#e8eaed;
overflow:hidden;font:15px/1.4 system-ui,-apple-system,"Segoe UI",sans-serif;
-webkit-user-select:none;user-select:none;-webkit-touch-callout:none}
canvas{display:block;width:100vw;height:100vh;height:100dvh;touch-action:none}
#say{position:fixed;left:50%;bottom:16px;transform:translateX(-50%);
background:#2a2d31;border-radius:8px;padding:8px 14px;display:none}
#type{position:fixed;display:none;font:inherit;color:#e8eaed;
background:#1c1e22;border:2px solid #4dadff;border-radius:6px;padding:0 10px;
-webkit-user-select:text;user-select:text}
)CSS";

constexpr const char *kScript = R"JS(
const canvas=document.getElementById('panel'),ctx=canvas.getContext('2d');
const say=document.getElementById('say'),type=document.getElementById('type');
const session=Math.random().toString(36).slice(2)+Date.now().toString(36);
const items=new Map();let order=[],size=[1,1],version=0,view=[1,0,0];
let typing=null,dirty=true;
const color=c=>`rgba(${c[0]},${c[1]},${c[2]},${c[3]})`;
function fit(){
  const d=window.devicePixelRatio||1,w=canvas.clientWidth,h=canvas.clientHeight;
  canvas.width=Math.round(w*d);canvas.height=Math.round(h*d);
  const s=Math.min(canvas.width/size[0],canvas.height/size[1]);
  view=[s,(canvas.width-size[0]*s)/2,(canvas.height-size[1]*s)/2];dirty=true;
}
function shape(i){
  ctx.fillStyle=ctx.strokeStyle=color(i.c);
  if(i.k==='r'){
    const o=Math.max(0,Math.min(i.o,i.r[2]/2,i.r[3]/2));
    ctx.beginPath();
    if(o>0&&ctx.roundRect)ctx.roundRect(i.r[0],i.r[1],i.r[2],i.r[3],o);
    else ctx.rect(...i.r);
    ctx.fill();
  }else if(i.k==='l'||i.k==='a'){
    ctx.beginPath();ctx.moveTo(i.p[0],i.p[1]);
    for(let n=2;n<i.p.length;n+=2)ctx.lineTo(i.p[n],i.p[n+1]);
    if(i.k==='a'){ctx.closePath();ctx.fill();return}
    ctx.lineWidth=i.w;ctx.lineCap='round';ctx.lineJoin='round';ctx.stroke();
  }else if(i.k==='t'){
    ctx.textBaseline='middle';
    ctx.textAlign=i.a==='l'?'left':i.a==='r'?'right':'center';
    ctx.font=`${i.w}px system-ui,-apple-system,"Segoe UI",sans-serif`;
    const x=i.r[0]+(i.a==='l'?0:i.a==='r'?i.r[2]:i.r[2]/2);
    ctx.fillText(i.t,x,i.r[1]+i.r[3]/2,Math.max(1,i.r[2]));
  }else if(i.k==='g')shade(i);
}
// A colour at each corner. One that goes both ways is a row under a row, each
// to the bottom, so that nothing is seen between them.
function shade(i){
  const [x,y,w,h]=i.r,[a,b,c,d]=i.g,same=(m,n)=>m.join()===n.join();
  const fill=(from,to,top,down)=>{
    const g=down?ctx.createLinearGradient(0,y,0,y+h)
                :ctx.createLinearGradient(x,0,x+w,0);
    g.addColorStop(0,color(from));g.addColorStop(1,color(to));
    ctx.fillStyle=g;ctx.fillRect(x,top,w,y+h-top);
  };
  if(same(a,c)&&same(b,d))return fill(a,b,y,false);
  if(same(a,b)&&same(c,d))return fill(a,c,y,true);
  const rows=Math.min(64,Math.ceil(h));
  const mix=(m,n,t)=>m.map((v,k)=>{
    const c=v+(n[k]-v)*t;return k<3?Math.round(c):c});
  for(let n=0;n<rows;++n){
    const t=(n+.5)/rows;fill(mix(a,c,t),mix(b,d,t),y+h*n/rows,false);
  }
}
function draw(){
  requestAnimationFrame(draw);
  if(!dirty)return;
  dirty=false;
  ctx.setTransform(1,0,0,1,0,0);ctx.clearRect(0,0,canvas.width,canvas.height);
  for(const id of order){
    const c=items.get(id);if(!c)continue;
    ctx.setTransform(view[0],0,0,view[0],view[1],view[2]);
    ctx.transform(c.m[0],c.m[3],c.m[1],c.m[4],c.m[2],c.m[5]);
    ctx.globalAlpha=c.o;
    for(const i of c.look){
      if(!i.q){shape(i);continue}
      ctx.save();ctx.beginPath();ctx.rect(...i.q);ctx.clip();
      shape(i);ctx.restore();
    }
  }
}
// A point of the page, 0 to 1 across a control, inside it or not.
function across(c,e){
  const d=window.devicePixelRatio||1,r=canvas.getBoundingClientRect();
  const x=((e.clientX-r.left)*d-view[1])/view[0]-c.m[2];
  const y=((e.clientY-r.top)*d-view[2])/view[0]-c.m[5];
  const det=c.m[0]*c.m[4]-c.m[1]*c.m[3]||1e-9;
  return[(c.m[4]*x-c.m[1]*y)/det/c.w,(c.m[0]*y-c.m[3]*x)/det/c.h];
}
function under(e){
  for(let n=order.length-1;n>=0;--n){
    const c=items.get(order[n]);if(!c||!(c.p||c.x))continue;
    if(c.a)return c;
    const[u,v]=across(c,e);
    if(u>=0&&v>=0&&u<=1&&v<=1)return c;
  }
  return null;
}
async function post(body){
  const reply=await fetch(location.href,{method:'POST',
    headers:{'Content-Type':'application/json'},
    body:JSON.stringify({token,session,...body})});
  if(reply.status===409){location.reload();throw 0}
  if(!reply.ok)throw new Error(reply.status===503?'Not playing.':
    'No answer ('+reply.status+').');
  return reply.json();
}
const wait=ms=>new Promise(done=>setTimeout(done,ms));
function trouble(text){say.textContent=text;say.style.display=text?'block':'none'}
async function listen(){
  for(;;){
    try{
      const now=await post({since:version});
      trouble('');
      if(now.version===undefined)continue;
      version=now.version;
      if(now.size&&(now.size[0]!==size[0]||now.size[1]!==size[1])){
        size=now.size;fit()}
      for(const i of now.items||[])items.set(i.id,i);
      if(now.order){order=now.order;
        for(const id of [...items.keys()])if(!order.includes(id))items.delete(id)}
      dirty=true;
    }catch(e){
      trouble(e&&e.message?e.message:'Connection lost.');version=0;
      await wait(1000);
    }
  }
}
// One send at a time: what comes meanwhile goes with the next, and of many
// moves of a finger the last.
let queue=[],sending=false;
async function send(event){
  const last=queue.findLast(q=>q[2]===event[2]);
  if(event[1]==='m'&&last&&last[1]==='m'){last[3]=event[3];last[4]=event[4]}
  else queue.push(event);
  if(sending)return;
  sending=true;
  while(queue.length){
    const events=queue;queue=[];
    try{await post({events:JSON.stringify(events)})}catch(e){}
  }
  sending=false;
}
const held=new Map(),fingers=[],taps=new Map();
function finger(id){
  let n=fingers.indexOf(id);
  if(n<0){n=fingers.indexOf(null);if(n<0)n=fingers.length;fingers[n]=id}
  return n;
}
canvas.addEventListener('pointerdown',e=>{
  e.preventDefault();if(typing)type.blur();
  const c=under(e);if(!c)return;
  if(c.x){edit(c);return}
  const n=finger(e.pointerId);
  if(n>=16){fingers[n]=null;return}
  canvas.setPointerCapture(e.pointerId);held.set(e.pointerId,c.id);
  // A text among other things is opened by a tap: a drag may scroll it.
  const[u,v]=across(c,e),x=u*c.w,y=v*c.h;
  const f=(c.f||[]).find(f=>x>=f[0]&&y>=f[1]&&x<=f[0]+f[2]&&y<=f[1]+f[3]);
  if(f)taps.set(e.pointerId,[e.clientX,e.clientY,f[4]]);
  send([c.id,'d',n,...across(c,e)]);
});
canvas.addEventListener('pointermove',e=>{
  const t=taps.get(e.pointerId);
  if(t&&Math.hypot(e.clientX-t[0],e.clientY-t[1])>8)taps.delete(e.pointerId);
  const c=items.get(held.get(e.pointerId));if(!c)return;
  send([c.id,'m',finger(e.pointerId),...across(c,e)]);
});
function up(e,phase){
  const id=held.get(e.pointerId);if(id===undefined)return;
  const n=finger(e.pointerId),c=items.get(id);
  held.delete(e.pointerId);fingers[n]=null;
  send([id,phase,n,...(c?across(c,e):[0,0])]);
  const t=taps.get(e.pointerId);taps.delete(e.pointerId);
  const f=t&&phase==='u'&&c&&(c.f||[]).find(f=>f[4]===t[2]);
  if(f)edit(c,f);
}
canvas.addEventListener('pointerup',e=>up(e,'u'));
canvas.addEventListener('pointercancel',e=>up(e,'c'));
canvas.addEventListener('contextmenu',e=>e.preventDefault());
canvas.addEventListener('wheel',e=>{
  e.preventDefault();const c=under(e);
  if(c&&c.p)send([c.id,'w',15,0,Math.max(-3,Math.min(3,-e.deltaY/60))]);
},{passive:false});
// All of it, or one place in it: where, how large, its name and its text.
function edit(c,f=[0,0,c.w,c.h,'',c.v]){
  const d=window.devicePixelRatio||1,s=view[0]/d;
  typing={layer:c.id,place:f[4]};type.value=f[5]||'';
  type.style.left=(view[1]/d+(c.m[0]*f[0]+c.m[1]*f[1]+c.m[2])*s)+'px';
  type.style.top=(view[2]/d+(c.m[3]*f[0]+c.m[4]*f[1]+c.m[5])*s)+'px';
  type.style.width=Math.max(120,f[2]*Math.hypot(c.m[0],c.m[3])*s)+'px';
  type.style.height=Math.max(36,f[3]*Math.hypot(c.m[1],c.m[4])*s)+'px';
  type.style.display='block';type.focus();type.select();
}
type.addEventListener('blur',()=>{
  if(!typing)return;
  const to=typing,text=type.value;typing=null;type.style.display='none';
  post({...to,text}).catch(()=>{});
});
type.addEventListener('keydown',e=>{
  if(e.isComposing)return;
  if(e.key==='Enter')type.blur();
  if(e.key==='Escape'){typing=null;type.style.display='none'}
});
window.addEventListener('resize',fit);
fit();draw();listen();
)JS";

} // namespace

std::string phPanelPageHtml(const std::string &title,
                            const std::string &token) {
  // Inside a script "</" would end it.
  std::string quoted = nlohmann::json(token).dump(
      -1, ' ', true, nlohmann::json::error_handler_t::replace);
  for (size_t at = 0; (at = quoted.find('<', at)) != std::string::npos;)
    quoted.replace(at, 1, "\\u003c");
  return std::format(
      "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
      "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1,"
      "maximum-scale=1,user-scalable=no,viewport-fit=cover\">"
      "<meta name=\"apple-mobile-web-app-capable\" content=\"yes\">"
      "<meta name=\"mobile-web-app-capable\" content=\"yes\">"
      "<title>{}</title><style>{}</style></head><body>"
      "<canvas id=\"panel\"></canvas><input id=\"type\" autocomplete=\"off\">"
      "<div id=\"say\"></div><script>const token={};{}</script></body></html>",
      phHtmlEscape(title), kStyle, quoted, kScript);
}
