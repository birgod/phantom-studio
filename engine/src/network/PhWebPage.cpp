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
