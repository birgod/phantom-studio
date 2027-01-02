#include "network/PhWebPage.hpp"

#include "core/PhHtml.hpp"

#include <format>

namespace {

// Attribute values: no line breaks to turn into <br>.
std::string attribute(const std::string &text) {
  std::string out;
  for (const char c : text) {
    switch (c) {
    case '&':
      out += "&amp;";
      break;
    case '<':
      out += "&lt;";
      break;
    case '>':
      out += "&gt;";
      break;
    case '"':
      out += "&quot;";
      break;
    case '\'':
      out += "&#39;";
      break;
    default:
      out += c;
    }
  }
  return out;
}

constexpr const char *kStyle = R"CSS(
:root{color-scheme:light dark;--accent:#2b7de9;--bg:#f6f7f8;--card:#fff;
--text:#1d1f21;--muted:#6b7075;--line:#dde0e3;--mine:#2b7de9;--mineText:#fff}
@media (prefers-color-scheme:dark){:root{--bg:#17181a;--card:#222427;
--text:#e6e7e8;--muted:#9a9ea3;--line:#34373b}}
*{box-sizing:border-box}
body{margin:0;font:15px/1.5 system-ui,-apple-system,"Segoe UI",sans-serif;
background:var(--bg);color:var(--text)}
main{max-width:720px;margin:0 auto;padding:24px 16px}
h1{font-size:20px;margin:0 0 4px}
.muted{color:var(--muted)}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;
padding:20px}
button{font:inherit;border:0;border-radius:8px;padding:9px 18px;
background:var(--accent);color:#fff;cursor:pointer}
button:disabled{opacity:.5;cursor:default}
button.plain{background:none;color:var(--muted);padding:4px 8px}
input,textarea,select{font:inherit;color:inherit;background:var(--bg);
border:1px solid var(--line);border-radius:8px;padding:8px 10px;width:100%}
textarea{resize:vertical}
input[type=checkbox]{width:auto}
)CSS";

std::string page(const std::string &title, const std::string &style,
                 const std::string &body) {
  return std::format("<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
                     "<meta name=\"viewport\" content=\"width=device-width,"
                     "initial-scale=1\"><title>{}</title><style>{}{}</style>"
                     "</head><body>{}</body></html>",
                     attribute(title), kStyle, style, body);
}

} // namespace

std::string phChatPageHtml(const std::string &title,
                           const std::string &greeting) {
  static constexpr const char *kChatStyle = R"CSS(
main{display:flex;flex-direction:column;height:100vh}
header{display:flex;align-items:center;gap:8px;margin-bottom:12px}
header h1{flex:1}
#log{flex:1;overflow-y:auto;display:flex;flex-direction:column;gap:10px;
padding:4px 0 12px}
.message{max-width:85%;padding:9px 13px;border-radius:12px;
white-space:pre-wrap;overflow-wrap:anywhere;background:var(--card);
border:1px solid var(--line);align-self:flex-start}
.message.mine{align-self:flex-end;background:var(--mine);color:var(--mineText);
border-color:var(--mine)}
.message.error{border-color:#d9534f;color:#d9534f}
form{display:flex;gap:8px}
form textarea{flex:1;height:44px;max-height:160px}
)CSS";
  static constexpr const char *kScript = R"JS(
const log=document.getElementById('log'),form=document.querySelector('form'),
box=form.querySelector('textarea'),send=form.querySelector('button');
const newSession=()=>{const s=(crypto.randomUUID?crypto.randomUUID():
Date.now().toString(36)+Math.random().toString(36).slice(2));
localStorage.setItem(key,s);return s};
const key='phantom-chat:'+location.pathname;
let session=localStorage.getItem(key)||newSession();
function say(text,kind){const d=document.createElement('div');
d.className='message '+(kind||'');d.textContent=text;log.appendChild(d);
log.scrollTop=log.scrollHeight;return d}
async function ask(){const text=box.value.trim();if(!text)return;
box.value='';say(text,'mine');send.disabled=true;const wait=say('…');
try{const r=await fetch(location.pathname,{method:'POST',
headers:{'Content-Type':'application/json'},
body:JSON.stringify({message:text,session})});
const j=await r.json().catch(()=>({error:r.statusText}));
if(r.ok&&j.answer!==undefined)wait.textContent=j.answer||'(no answer)';
else{wait.textContent=j.error||('HTTP '+r.status);wait.classList.add('error')}}
catch(e){wait.textContent=String(e);wait.classList.add('error')}
send.disabled=false;box.focus()}
form.addEventListener('submit',e=>{e.preventDefault();ask()});
box.addEventListener('keydown',e=>{if(e.key==='Enter'&&!e.shiftKey&&
!e.isComposing){e.preventDefault();ask()}});
document.getElementById('new').addEventListener('click',()=>{
session=newSession();log.querySelectorAll('.message:not(.greeting)')
.forEach(m=>m.remove());box.focus()});
)JS";
  const std::string greet =
      greeting.empty() ? std::string()
                       : std::format("<div class=\"message greeting\">{}</div>",
                                     phHtmlEscape(greeting));
  return page(
      title, kChatStyle,
      std::format("<main><header><h1>{}</h1><button class=\"plain\" "
                  "id=\"new\" type=\"button\">New chat</button></header>"
                  "<div id=\"log\">{}</div><form><textarea "
                  "placeholder=\"Message\" autofocus></textarea><button "
                  "type=\"submit\">Send</button></form></main><script>{}"
                  "</script>",
                  phHtmlEscape(title), greet, kScript));
}

std::string phFormPageHtml(const std::string &title,
                           const std::string &description,
                           const std::vector<PhWebFormField> &fields,
                           const std::string &submitLabel) {
  static constexpr const char *kFormStyle = R"CSS(
.field{margin:16px 0}
.field label{display:block;font-weight:600;margin-bottom:6px}
.field.check label{display:flex;gap:8px;align-items:center;font-weight:400}
.required{color:#d9534f;margin-left:2px}
)CSS";
  bool hasFile = false;
  std::string body;
  for (const auto &field : fields) {
    const std::string name = attribute(field.name);
    const std::string label =
        phHtmlEscape(field.label.empty() ? field.name : field.label);
    const std::string required = field.required ? " required" : "";
    const std::string star =
        field.required ? "<span class=\"required\">*</span>" : "";
    const std::string value = attribute(field.value);
    if (field.type == "bool") {
      const bool on = field.value == "true" || field.value == "1";
      body += std::format("<div class=\"field check\"><label><input "
                          "type=\"checkbox\" name=\"{}\" value=\"true\"{}{}>"
                          "{}{}</label></div>",
                          name, on ? " checked" : "", required, label, star);
      continue;
    }
    std::string input;
    if (field.type == "paragraph") {
      input = std::format("<textarea name=\"{}\" id=\"{}\" rows=\"5\"{}>{}"
                          "</textarea>",
                          name, name, required, phHtmlEscape(field.value));
    } else if (field.type == "choice") {
      input =
          std::format("<select name=\"{}\" id=\"{}\"{}>", name, name, required);
      for (const auto &choice : field.choices)
        input += std::format("<option{}>{}</option>",
                             choice == field.value ? " selected" : "",
                             phHtmlEscape(choice));
      input += "</select>";
    } else {
      static constexpr std::pair<const char *, const char *> kInputs[] = {
          {"number", "number"},     {"email", "email"}, {"date", "date"},
          {"password", "password"}, {"file", "file"},
      };
      std::string type = "text";
      for (const auto &[form, html] : kInputs)
        if (field.type == form)
          type = html;
      hasFile = hasFile || type == "file";
      input = std::format(
          "<input type=\"{}\" name=\"{}\" id=\"{}\"{}{}{}>", type, name, name,
          type == "file" ? std::string() : " value=\"" + value + "\"",
          type == "number" ? " step=\"any\"" : "", required);
    }
    body += std::format(
        "<div class=\"field\"><label for=\"{}\">{}{}</label>{}</div>", name,
        label, star, input);
  }
  const std::string intro =
      description.empty()
          ? std::string()
          : std::format("<p class=\"muted\">{}</p>", phHtmlEscape(description));
  return page(
      title, kFormStyle,
      std::format("<main><div class=\"card\"><h1>{}</h1>{}<form "
                  "method=\"post\"{}>{}<button type=\"submit\">{}"
                  "</button></form></div></main>",
                  phHtmlEscape(title), intro,
                  hasFile ? " enctype=\"multipart/form-data\"" : "", body,
                  phHtmlEscape(submitLabel.empty() ? std::string("Submit")
                                                   : submitLabel)));
}

std::string phMessagePageHtml(const std::string &title,
                              const std::string &message, bool isError) {
  return page(title, ".message{white-space:normal;margin:12px 0 20px}",
              std::format("<main><div class=\"card\"><h1>{}</h1><p "
                          "class=\"message{}\">{}</p><a "
                          "href=\"\">Back</a></div></main>",
                          phHtmlEscape(title), isError ? " muted" : "",
                          phHtmlEscape(message)));
}

std::string phControlPanelPageHtml(const std::string &title) {
  static constexpr const char *kPanelStyle = R"CSS(
main{max-width:1200px}
header{display:flex;align-items:center;gap:12px;margin-bottom:12px}
header h1{flex:1;overflow:hidden;text-overflow:ellipsis}
#state{font-size:13px;color:#d9534f;text-align:right}
nav{display:flex;flex-wrap:wrap;gap:6px;margin-bottom:12px}
nav:empty{display:none}
.plain{border:1px solid var(--line)!important}
.on{background:var(--accent)!important;color:#fff!important}
#controls{display:grid;gap:12px;align-items:start;
grid-template-columns:repeat(auto-fill,minmax(240px,1fr))}
.offline #controls{opacity:.45;pointer-events:none}
.control{background:var(--card);border:1px solid var(--line);
border-radius:10px;padding:12px}
.head{display:flex;gap:8px;margin-bottom:8px;font-weight:600}
.head span:first-child{flex:1;overflow-wrap:anywhere}
.head .value{color:var(--muted);font-weight:400;
font-variant-numeric:tabular-nums}
.control button{min-height:48px;width:100%;overflow-wrap:anywhere}
.press:active{filter:brightness(.8)}
.choices{display:flex;flex-wrap:wrap;gap:6px}
.choices button{flex:1 1 auto;width:auto}
input[type=range]{padding:0;height:44px;border:0;background:none;
accent-color:var(--accent);touch-action:none}
input[type=color]{height:48px;padding:4px}
.pad{position:relative;aspect-ratio:1;border-radius:8px;background:var(--bg);
border:1px solid var(--line);touch-action:none;cursor:crosshair}
.dot{position:absolute;width:22px;height:22px;margin:-11px;border-radius:50%;
background:var(--accent);pointer-events:none}
.wide{grid-column:1/-1}
.wide .choices+.choices{margin-top:12px}
.next{border-color:var(--accent)!important}
.control button:disabled{opacity:.45}
.shown{min-height:24px;white-space:pre-wrap;overflow-wrap:anywhere}
)CSS";
  static constexpr const char *kScript = R"JS(
const byId=id=>document.getElementById(id);
const make=(tag,cls,text)=>{const e=document.createElement(tag);
if(cls)e.className=cls;if(text!==undefined)e.textContent=text;return e};
const show=n=>typeof n==='number'?String(+n.toPrecision(4)):String(n??'');
let panel=null,tab='',values=[],shows=[];
const held=new Map();
const say=text=>{byId('state').textContent=text};

// What is to be sent: the newest value of each control, every press, one at a
// time. What could not be sent is dropped: late is worse than not at all.
let queue=[],sending=false;
async function send(){
if(sending)return;sending=true;
while(queue.length){
const {control,revision,value,press}=queue.shift();
const body=press?{control,revision}:{control,revision,value};
try{
const r=await fetch(location.pathname,{method:'POST',
headers:{'Content-Type':'application/json'},body:JSON.stringify(body)});
if(r.ok)say('');
else say((await r.json().catch(()=>({}))).error||('HTTP '+r.status));
}catch(e){queue=[];say('Not sent.')}
}
sending=false}
function put(control,value){
hold(control);
const waiting=queue.find(q=>!q.press&&!q.each&&q.control===control&&
q.revision===panel.revision);
if(waiting)waiting.value=value;
else queue.push({control,revision:panel.revision,value});
send()}
// Every one of these is meant, as a press is.
function ask(control,value){
queue.push({control,revision:panel.revision,value,press:false,each:true});send()}
function press(control){
queue.push({control,revision:panel.revision,press:true});send()}

// A control in somebody's hand does not follow what comes in, or it would be
// pulled from under it; it does once it was let go of for a moment.
function hold(i){
clearTimeout(held.get(i));
held.set(i,setTimeout(()=>{held.delete(i);show1(i)},400))}
function show1(i){if(!held.has(i)&&shows[i]&&values[i]!==undefined)
shows[i](values[i])}

const makers={
slider(c,i,box,head){
const input=make('input');input.type='range';input.min=c.min;input.max=c.max;
input.step=(c.max-c.min)/1000||'any';input.setAttribute('aria-label',c.name);
input.addEventListener('input',()=>{head.textContent=show(+input.value);
put(i,+input.value)});
box.append(input);
return v=>{input.value=v;head.textContent=show(v)}},
field(c,i,box){
const input=make('input');input.setAttribute('aria-label',c.name);
if(c.numeric){input.type='number';input.step='any'}
input.addEventListener('change',()=>{
if(!c.numeric)put(i,input.value);
else if(input.value!=='')put(i,+input.value)});
box.append(input);
return v=>{if(document.activeElement!==input)input.value=v}},
toggle(c,i,box){
const button=make('button','plain');let on=false;
const set=v=>{on=!!v;button.textContent=on?'On':'Off';
button.classList.toggle('on',on);button.setAttribute('aria-pressed',on)};
button.setAttribute('aria-label',c.name);
button.addEventListener('click',()=>{set(!on);put(i,on)});
box.append(button);return set},
choice(c,i,box){
const row=make('div','choices');
const set=v=>{for(const b of row.children)
b.classList.toggle('on',b.textContent===v)};
for(const text of c.choices){const b=make('button','plain',text);
b.addEventListener('click',()=>{set(text);put(i,text)});row.append(b)}
box.append(row);return set},
color(c,i,box){
const input=make('input');input.type='color';let alpha=1;
input.setAttribute('aria-label',c.name);
input.addEventListener('input',()=>{const h=input.value;
put(i,[1,3,5].map(k=>parseInt(h.slice(k,k+2),16)/255).concat(alpha))});
box.append(input);
return v=>{alpha=v[3]??1;input.value='#'+v.slice(0,3).map(x=>
Math.round(Math.min(1,Math.max(0,x))*255).toString(16).padStart(2,'0'))
.join('')}},
pad(c,i,box,head){
const area=make('div','pad'),dot=make('div','dot');area.append(dot);
const size=(c.max-c.min)||1;
const set=v=>{dot.style.left=100*(v[0]-c.min)/size+'%';
dot.style.top=100-100*(v[1]-c.min)/size+'%';
head.textContent=v.map(show).join(', ')};
const move=e=>{const r=area.getBoundingClientRect();
const at=[(e.clientX-r.left)/r.width,1-(e.clientY-r.top)/r.height]
.map(t=>c.min+Math.min(1,Math.max(0,t))*size);set(at);put(i,at)};
area.addEventListener('pointerdown',e=>{area.setPointerCapture(e.pointerId);
move(e)});
area.addEventListener('pointermove',e=>{if(area.hasPointerCapture(e.pointerId))
move(e)});
box.append(area);return set},
button(c,i,box){
const button=make('button','press',c.name);
button.addEventListener('click',()=>press(i));
box.append(button);return ()=>{}},
flow(c,i,box,head){
box.classList.add('wide');
const states=make('div','choices'),bar=make('div','choices');
const text=make('div','muted');let first=false;
const buttons=c.states.map(s=>{const b=make('button','plain',s.name);
b.addEventListener('click',()=>ask(i,first?{prepare:s.id}:{go:s.id}));
states.append(b);return [s,b]});
const mode=make('button','plain','Make ready first');
const take=make('button','plain','Take');
const drop=make('button','plain','Let go');
mode.setAttribute('aria-pressed',false);
mode.addEventListener('click',()=>{first=!first;
mode.classList.toggle('on',first);mode.setAttribute('aria-pressed',first)});
take.addEventListener('click',()=>ask(i,{take:true}));
drop.addEventListener('click',()=>ask(i,{letGo:true}));
bar.append(mode,take,drop);box.append(states,bar,text);
return v=>{const on=!!v.playing,free=on&&!v.led;
const s=v.seconds||0;
head.textContent=on&&v.on?Math.floor(s/60)+':'+String(s%60).padStart(2,'0'):'';
for(const [state,b] of buttons){b.classList.toggle('on',state.id===v.on);
b.classList.toggle('next',state.id===v.next);b.disabled=!free;
b.setAttribute('aria-pressed',state.id===v.on)}
mode.disabled=!free;take.disabled=drop.disabled=!free||!v.held;
take.classList.toggle('on',free&&!!v.held&&!!v.ready);
text.textContent=!on?'It does not play.':v.problem||
(v.led?'Another machine leads the show.':'')}},
display(c,i,box){
const text=make('div','shown');box.append(text);
return v=>{text.textContent=show(v)}}};

function draw(){
const pages=[...new Set(panel.controls.map(c=>c.page))];
if(!pages.includes(tab))tab=pages[0]??'';
const nav=byId('tabs');nav.replaceChildren();
if(pages.length>1)for(const name of pages){
const b=make('button','plain'+(name===tab?' on':''),name||'Main');
b.addEventListener('click',()=>{tab=name;draw()});nav.append(b)}
const grid=byId('controls');grid.replaceChildren();shows=[];
panel.controls.forEach((c,i)=>{
if(c.page!==tab)return;
const box=make('section','control'),head=make('span','value');
if(c.kind!=='button'){const top=make('div','head');
top.append(make('span','',c.name),head);box.append(top)}
shows[i]=(makers[c.kind]||makers.display)(c,i,box,head);
if(c.description)box.append(make('div','muted',c.description));
grid.append(box);show1(i)})}

function follow(){
const events=new EventSource(location.pathname.replace(/\/$/,'')+'/events');
const offline=on=>document.body.classList.toggle('offline',on);
offline(true);
events.addEventListener('panel',e=>{
panel=JSON.parse(e.data);values=[];queue=[];
for(const timer of held.values())clearTimeout(timer);held.clear();
document.title=panel.title;byId('title').textContent=panel.title;
offline(false);say('');draw()});
events.addEventListener('values',e=>{
for(const [i,v] of Object.entries(JSON.parse(e.data))){
values[i]=v;show1(+i)}});
events.addEventListener('refused',e=>{events.close();offline(true);
say(JSON.parse(e.data))});
events.addEventListener('error',()=>{offline(true);queue=[];
say('Not connected.');
if(events.readyState===EventSource.CLOSED)setTimeout(follow,2000)})}
follow();
)JS";
  return page(title, kPanelStyle,
              std::format("<main><header><h1 id=\"title\">{}</h1><span "
                          "id=\"state\" role=\"status\"></span></header>"
                          "<nav id=\"tabs\"></nav><div id=\"controls\"></div>"
                          "</main><script>{}</script>",
                          phHtmlEscape(title), kScript));
}
