#include "output/PhSitePage.hpp"

namespace {

constexpr const char *kStart = R"HTML(<!DOCTYPE html><html><head>
<meta charset="utf-8"><title>Setup</title>
<meta name="viewport" content="width=device-width,initial-scale=1"><style>
:root{color-scheme:light dark;--accent:#2b7de9;--bg:#f6f7f8;--card:#fff;
--text:#1d1f21;--muted:#6b7075;--line:#dde0e3}
@media (prefers-color-scheme:dark){:root{--bg:#17181a;--card:#222427;
--text:#e6e7e8;--muted:#9a9ea3;--line:#34373b}}
*{box-sizing:border-box}
body{margin:0;font:15px/1.5 system-ui,-apple-system,"Segoe UI",sans-serif;
background:var(--bg);color:var(--text)}
main{max-width:860px;margin:0 auto;padding:24px 16px}
h1{font-size:20px;margin:0}
h2{font-size:15px;margin:28px 0 8px;color:var(--muted);font-weight:600}
p{margin:4px 0;color:var(--muted)}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;
padding:16px;margin-bottom:12px}
.head{display:flex;align-items:center;gap:8px;margin-bottom:12px;
min-height:32px}
.head b{flex:1;overflow-wrap:anywhere}
.row{display:grid;grid-template-columns:140px 1fr;gap:8px 12px;
align-items:center;margin-top:8px}
.sizes{display:flex;gap:8px;align-items:center}
button{font:inherit;border:1px solid var(--line);border-radius:8px;
padding:4px 12px;background:var(--bg);color:var(--text);cursor:pointer}
input,select{font:inherit;color:inherit;background:var(--bg);
border:1px solid var(--line);border-radius:8px;padding:7px 10px;width:100%;
min-width:0}
input[type=checkbox]{width:20px;height:20px;margin:0;
accent-color:var(--accent)}
input[type=range]{padding:0;border:0;background:none;
accent-color:var(--accent)}
.slide{display:grid;grid-template-columns:1fr 64px;gap:8px;align-items:center}
.slide span{color:var(--muted);text-align:right;
font-variant-numeric:tabular-nums}
svg{display:block;width:100%;background:#0b0c0e;border-radius:8px;
touch-action:none}
svg:focus{outline:2px solid var(--accent)}
.rest{fill:none;stroke:#4a4f55;stroke-dasharray:6 6}
.mesh{fill:none;stroke:#4dadff}
.point{fill:#4dadff;cursor:grab}
.point.on{fill:#ffb020}
line,path,rect{vector-effect:non-scaling-stroke}
#say{position:fixed;left:50%;bottom:16px;transform:translateX(-50%);
background:#b3261e;color:#fff;border-radius:8px;padding:8px 14px}
#say:empty{display:none}
</style></head><body><main><h1>Setup</h1>
<p>What is set here is kept on this computer, and the show stays as it is.</p>
<div id="all"></div></main><div id="say"></div><script>)HTML";

constexpr const char *kScript = R"JS(
const all=document.getElementById('all'),say=document.getElementById('say');
const make=(tag,cls,text)=>{const e=document.createElement(tag);
if(cls)e.className=cls;if(text!==undefined)e.textContent=text;return e};
const draw=(tag,cls)=>{
const e=document.createElementNS('http://www.w3.org/2000/svg',tag);
if(cls)e.setAttribute('class',cls);return e};

// One at a time, and of what is being dragged only the newest.
let queue=[],sending=false,state=null,holding=false;
async function send(what){
const same=what.set&&queue.findIndex(q=>q.set&&!q.set.keep&&
q.set.target===what.set.target&&q.set.property===what.set.property);
if(what.set&&same>=0)queue[same]=what;else queue.push(what);
if(sending)return;
sending=true;
while(queue.length){
const next=queue.shift();
try{
const r=await fetch(location.pathname,{method:'POST',
headers:{'Content-Type':'application/json'},body:JSON.stringify(next)});
if(!r.ok)throw 0;
const answer=await r.json();
say.textContent=answer.error||'';
if(answer.state&&!queue.length&&!holding){state=answer.state;show()}
}catch(e){queue=[];say.textContent='The show does not answer. Is it running?'}
}
sending=false}
const put=(target,property,value,keep=true)=>
send({set:{target,property,value,keep},describe:keep});

function card(item,about){
const box=make('div','card'),head=make('div','head');
head.append(make('b','',item.name||'Untitled'));
if(about)head.append(make('span','',about));
if(item.isChanged){
const back=make('button','','As it came');
back.addEventListener('click',()=>send({reset:item.id}));head.append(back)}
box.append(head);box.key=item.id;return box}
// `key` finds a control again once all of them were made anew.
function row(box,label,input){
(input.querySelector?.('input')||input).dataset.key=box.key+label;
const line=make('label','row');line.append(make('span','',label),input);
box.append(line);return input}
function choice(options,now,chosen){
const select=make('select');
for(const [value,text] of options){
const o=make('option','',text);o.value=value;select.append(o)}
select.value=now;
select.addEventListener('change',()=>chosen(select.value));return select}

function output(o){
const box=card(o);
if(o.options===undefined){
const input=make('input');input.value=o.deviceId;
input.placeholder='The first there is';
input.addEventListener('change',()=>put(o.id,'deviceId',input.value.trim()));
row(box,'Device',input);return box}
row(box,'Screen',choice(o.options.map(s=>[s,s]),o.screen,
v=>put(o.id,'screen',v)));
const full=make('input');full.type='checkbox';full.checked=o.fullscreen;
full.addEventListener('change',()=>put(o.id,'fullscreen',full.checked));
row(box,'Fill the screen',full);
if(!o.fullscreen){
const sizes=make('span','sizes'),inputs=['x','y'].map(k=>{
const i=make('input');i.type='number';i.min=1;i.value=o.windowSize[k];
i.setAttribute('aria-label',k==='x'?'Width':'Height');
i.addEventListener('change',()=>{
const [x,y]=inputs.map(n=>Math.round(+n.value));
if(x>0&&y>0)put(o.id,'windowSize',{x,y})});return i});
sizes.append(inputs[0],make('span','','×'),inputs[1]);
const line=make('div','row');line.append(make('span','','Window'),sizes);
box.append(line)}
return box}

// Of a shape: the point that the arrow keys move, across redraws.
const chosen=new Map();
function shape(s){
const box=card(s,s.scene),warp=s.warp,cols=warp.grid.x,rows=warp.grid.y;
const w=Math.max(1,s.size?.x||16),h=Math.max(1,s.size?.y||9);
const W=1000,H=W*h/w,pad=.12,svg=draw('svg');
svg.setAttribute('viewBox',
`${-W*pad} ${-H*pad} ${W*(1+2*pad)} ${H*(1+2*pad)}`);
svg.setAttribute('tabindex',0);svg.setAttribute('role','application');
svg.setAttribute('aria-label',`Corners of ${s.name}`);
const points=warp.controlPoints.map(p=>({x:p.x,y:p.y}));
// The picture's y goes up.
const at=p=>[p.x*W,(1-p.y)*H];
const rest=draw('rect','rest');rest.setAttribute('width',W);
rest.setAttribute('height',H);
const mesh=draw('path','mesh'),dots=points.map(()=>draw('circle','point'));
svg.append(rest,mesh,...dots);
let on=Math.min(chosen.get(s.id)??-1,points.length-1);
function redraw(){
let d='';const go=(a,b)=>{d+=`M${at(points[a])}L${at(points[b])}`};
for(let r=0;r<rows;++r)for(let c=0;c<cols;++c){
const i=r*cols+c;if(c+1<cols)go(i,i+1);if(r+1<rows)go(i,i+cols)}
mesh.setAttribute('d',d);
dots.forEach((e,i)=>{const [x,y]=at(points[i]);
e.setAttribute('cx',x);e.setAttribute('cy',y);e.setAttribute('r',14);
e.setAttribute('class',i===on?'point on':'point')})}
const tell=keep=>put(s.id,'warp',{...warp,controlPoints:points},keep);
let grip=null;
svg.addEventListener('pointerdown',e=>{
const m=svg.getScreenCTM().inverse(),p=new DOMPoint(e.clientX,e.clientY)
.matrixTransform(m);
let best=-1,near=60;
points.forEach((q,i)=>{const [x,y]=at(q),r=Math.hypot(x-p.x,y-p.y);
if(r<near){near=r;best=i}});
if(best<0)return;
on=best;chosen.set(s.id,on);holding=true;svg.setPointerCapture(e.pointerId);
const [x,y]=at(points[on]);grip=[x-p.x,y-p.y];redraw()});
svg.addEventListener('pointermove',e=>{
if(!grip)return;
const p=new DOMPoint(e.clientX,e.clientY)
.matrixTransform(svg.getScreenCTM().inverse());
points[on]={x:(p.x+grip[0])/W,y:1-(p.y+grip[1])/H};redraw();tell(false)});
const drop=()=>{if(grip){grip=null;holding=false;tell(true)}};
svg.addEventListener('pointerup',drop);
svg.addEventListener('pointercancel',drop);
svg.addEventListener('keydown',e=>{
const by={ArrowLeft:[-1,0],ArrowRight:[1,0],ArrowUp:[0,1],
ArrowDown:[0,-1]}[e.key];
if(!by||on<0)return;
e.preventDefault();
const step=e.shiftKey?10:1;
points[on]={x:points[on].x+by[0]*step/w,y:points[on].y+by[1]*step/h};
redraw();clearTimeout(svg.later);holding=true;tell(false);
svg.later=setTimeout(()=>{holding=false;tell(true)},500)});
svg.dataset.key=s.id;redraw();box.append(svg,make('p','',
'Drag a point, or move the chosen one with the arrow keys: one pixel, or '+
'ten with Shift.'));
return box}

function blend(b){
const box=card(b,b.scene);
for(const side of ['Left','Right','Top','Bottom']){
const slide=(label,name,max,text)=>{
const line=make('span','slide'),input=make('input'),value=make('span');
input.type='range';input.min=name.startsWith('gamma')?.2:0;input.max=max;
input.step=.001;input.value=b[name];
const tell=()=>{value.textContent=text(+input.value)};tell();
input.addEventListener('input',()=>{holding=true;tell();
put(b.id,name,+input.value,false)});
input.addEventListener('change',()=>{holding=false;
put(b.id,name,+input.value)});
line.append(input,value);row(box,label,line)};
slide(side,'width'+side,.5,v=>(v*100).toFixed(1)+' %');
if(b['width'+side]>0)
slide(side+', curve','gamma'+side,4,v=>v.toFixed(2))}
return box}

function show(){
const key=document.activeElement?.dataset.key;all.replaceChildren();
const part=(title,items,maker)=>{
if(!items.length)return;
all.append(make('h2','',title));
all.append(...items.map(maker))};
part('Outputs',state.outputs,output);
part('Shapes',state.shapes,shape);
part('Edge blending',state.blends,blend);
all.append(make('h2','','Sound'));
const box=make('div','card'),now=state.sound.device;
const devices=state.sound.devices.map(d=>[d.id,d.name]);
if(now&&!devices.some(d=>d[0]===now))devices.push([now,now+' (not there)']);
row(box,'Comes out of',choice([['','The system’s own'],...devices],now,
v=>put('sound','outputDevice',v)));
all.append(box);
if(key)[...all.querySelectorAll('[data-key]')]
.find(e=>e.dataset.key===key)?.focus({preventScroll:true})}
addEventListener('focus',()=>{if(!holding)send({})});
send({});
)JS";

} // namespace

std::string phSitePageHtml() {
  return std::string(kStart) + kScript + "</script></body></html>";
}
