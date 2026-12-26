#include "PhHelperScripts.hpp"

#include <functional>
#include <map>
#include <string>
#include <utility>

#include "include/cef_v8.h"

namespace {

using Function =
    std::function<CefRefPtr<CefV8Value>(const CefV8ValueList &, CefString &)>;

class Native : public CefV8Handler {
public:
  explicit Native(Function function) : _function(std::move(function)) {}
  bool Execute(const CefString &, CefRefPtr<CefV8Value>,
               const CefV8ValueList &arguments, CefRefPtr<CefV8Value> &result,
               CefString &exception) override {
    result = _function(arguments, exception);
    return true;
  }

private:
  Function _function;
  IMPLEMENT_REFCOUNTING(Native);
};

// What an application would not want at once by mistake: a page's whole canvas
// as text is about as large.
constexpr size_t kLargest = 16u << 20;

// Runs the code once the page's elements are there, and tells of the outcome:
// done(ok, JSON or what went wrong).
constexpr const char *kRunner = R"js(
((run, json, done) => {
  const there = document.readyState === 'loading'
      ? new Promise(r => document.addEventListener('DOMContentLoaded', r,
                                                   {once: true}))
      : Promise.resolve();
  there.then(() => run(json === '' ? undefined : JSON.parse(json)))
      .then(r => done(true, JSON.stringify(r) ?? 'null'))
      .catch(e => {
        const line = /phantom-script:(\d+)/.exec(e?.stack);
        done(false, String(e) + (line ? ` (line ${line[1]})` : ''));
      });
}))js";

// Gives `phantom` its on(name, function), and comes to what tells those that
// listen. One that listens for something kept is told it at once -- after the
// script it is in, which may not be done with what it needs. What is told once
// waits until the page's scripts have had their chance to listen.
constexpr const char *kEars = R"js(
((phantom) => {
  const kept = new Map();
  const ears = new Map();
  const late = [];
  let open = document.readyState !== 'loading';
  const tellOne = (ear, name, json) => {
    ear.told = true;
    try {
      ear.hear(json === '' ? undefined : JSON.parse(json), name);
    } catch (e) {
      reportError(e);
    }
  };
  const tell = (name, json) => {
    const there = ears.get(name);
    for (const ear of [...(there ?? [])])
      if (there.has(ear))
        tellOne(ear, name, json);
  };
  if (!open)
    document.addEventListener('DOMContentLoaded', () => setTimeout(() => {
      open = true;
      for (const [name, json] of late.splice(0))
        tell(name, json);
    }), {once: true});
  Object.defineProperty(phantom, 'on', {enumerable: true, value: (name, hear) => {
    if (typeof name !== 'string' || typeof hear !== 'function')
      throw new TypeError('phantom.on(name, function) needs both');
    const ear = {hear, told: false};
    if (!ears.has(name))
      ears.set(name, new Set());
    ears.get(name).add(ear);
    if (kept.has(name))
      queueMicrotask(() => {
        if (!ear.told && ears.get(name).has(ear))
          tellOne(ear, name, kept.get(name));
      });
    return () => { ears.get(name).delete(ear); };
  }});
  return (name, json, keep) => {
    if (keep)
      kept.set(name, json);
    if (keep || open)
      tell(name, json);
    else
      late.push([name, json]);
  };
}))js";

// Calls `drawn` once something the page has drawn is there to see, or once it
// is known to have nothing to draw: a blank one never does. By its turns to
// draw and not by time, as those wait for what was drawn where that takes long.
constexpr const char *kWatcher = R"js(
((drawn) => {
  new PerformanceObserver(drawn).observe({type: 'paint', buffered: true});
  let turns = 10;
  const blank = () => turns-- > 0 ? requestAnimationFrame(blank) : drawn();
  if (document.readyState === 'complete')
    blank();
  else
    addEventListener('load', blank, {once: true});
  return true;
}))js";

void ran(CefRefPtr<CefFrame> frame, int id, bool ok, const CefString &text) {
  auto message = CefProcessMessage::Create(PhHelperScripts::kRan);
  const auto arguments = message->GetArgumentList();
  arguments->SetInt(0, id);
  arguments->SetBool(1, ok);
  arguments->SetString(2, text);
  frame->SendProcessMessage(PID_BROWSER, message);
}

class Scripts : public CefRenderProcessHandler {
public:
  void OnContextCreated(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        CefRefPtr<CefV8Context> context) override {
    // An advertisement in a frame of the page has nothing to say.
    if (!frame->IsMain())
      return;
    auto phantom = CefV8Value::CreateObject(nullptr, nullptr);
    phantom->SetValue(
        "send",
        CefV8Value::CreateFunction(
            "send", new Native([frame, context](const CefV8ValueList &given,
                                                CefString &exception) {
              const auto nothing = CefV8Value::CreateUndefined();
              if (given.empty() || !given[0]->IsString()) {
                exception = "phantom.send(name, value) needs a name";
                return nothing;
              }
              CefString json;
              if (given.size() > 1) {
                const auto stringify =
                    context->GetGlobal()->GetValue("JSON")->GetValue(
                        "stringify");
                const auto text =
                    stringify->ExecuteFunction(nullptr, {given[1]});
                if (!text) {
                  const auto why = stringify->GetException();
                  exception = why ? why->GetMessage()
                                  : CefString("The value cannot be sent");
                  return nothing;
                }
                if (text->IsString())
                  json = text->GetStringValue();
              }
              if (json.length() > kLargest) {
                exception = "The value is too large to be sent";
                return nothing;
              }
              auto message =
                  CefProcessMessage::Create(PhHelperScripts::kMessage);
              message->GetArgumentList()->SetString(0,
                                                    given[0]->GetStringValue());
              message->GetArgumentList()->SetString(1, json);
              frame->SendProcessMessage(PID_BROWSER, message);
              return nothing;
            })),
        V8_PROPERTY_ATTRIBUTE_READONLY);
    CefRefPtr<CefV8Value> ears;
    CefRefPtr<CefV8Exception> why;
    if (context->Eval(kEars, "phantom-ears", 1, ears, why) && ears &&
        ears->IsFunction())
      if (auto teller = ears->ExecuteFunction(nullptr, {phantom});
          teller && teller->IsFunction())
        _tellers[browser->GetIdentifier()] = {context, teller};
    context->GetGlobal()->SetValue("phantom", phantom,
                                   V8_PROPERTY_ATTRIBUTE_DONTENUM);
  }

  void OnContextReleased(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>,
                         CefRefPtr<CefV8Context> context) override {
    if (const auto found = _tellers.find(browser->GetIdentifier());
        found != _tellers.end() && found->second.context->IsSame(context))
      _tellers.erase(found);
  }

  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame, CefProcessId,
                                CefRefPtr<CefProcessMessage> message) override {
    const auto arguments = message->GetArgumentList();
    if (message->GetName() == PhHelperScripts::kSay) {
      say(browser, frame, arguments);
      return true;
    }
    if (message->GetName() == PhHelperScripts::kWatch) {
      watch(frame);
      return true;
    }
    if (message->GetName() != PhHelperScripts::kRun)
      return false;
    run(frame, arguments->GetInt(0), arguments->GetString(1).ToString(),
        arguments->GetString(2));
    return true;
  }

private:
  struct Teller {
    CefRefPtr<CefV8Context> context;
    CefRefPtr<CefV8Value> function;
  };
  std::map<int, Teller> _tellers; // of each browser's page, by its number

  void say(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
           CefRefPtr<CefListValue> arguments) {
    // A page without a script has nobody who listens, and gets its `phantom`
    // only now.
    const auto context = frame->GetV8Context();
    if (!context || !context->Enter())
      return;
    if (const auto found = _tellers.find(browser->GetIdentifier());
        found != _tellers.end() && found->second.context->IsSame(context)) {
      const auto function = found->second.function;
      function->ExecuteFunction(
          nullptr, {CefV8Value::CreateString(arguments->GetString(0)),
                    CefV8Value::CreateString(arguments->GetString(1)),
                    CefV8Value::CreateBool(arguments->GetBool(2))});
    }
    context->Exit();
  }

  static void watch(CefRefPtr<CefFrame> frame) {
    const auto drawn = [frame] {
      frame->SendProcessMessage(
          PID_BROWSER, CefProcessMessage::Create(PhHelperScripts::kDrawn));
    };
    const auto context = frame->GetV8Context();
    if (!context || !context->Enter()) {
      drawn();
      return;
    }
    CefRefPtr<CefV8Value> watcher;
    CefRefPtr<CefV8Exception> why;
    // A page may have put something else in the place of what this uses.
    const bool watched =
        context->Eval(kWatcher, "phantom-watcher", 1, watcher, why) &&
        watcher && watcher->IsFunction() &&
        watcher->ExecuteFunction(
            nullptr, {CefV8Value::CreateFunction(
                         "drawn", new Native([drawn](const CefV8ValueList &,
                                                     CefString &) {
                           drawn();
                           return CefV8Value::CreateUndefined();
                         }))});
    context->Exit();
    if (!watched)
      drawn();
  }

  static void run(CefRefPtr<CefFrame> frame, int id, const std::string &code,
                  const CefString &json) {
    const auto context = frame->GetV8Context();
    if (!context || !context->Enter()) {
      ran(frame, id, false, "The page runs no scripts.");
      return;
    }
    CefRefPtr<CefV8Value> function;
    CefRefPtr<CefV8Value> runner;
    CefRefPtr<CefV8Exception> why;
    // An expression is its own result, as in a browser's console; anything
    // else says what its result is by `return`. The end is on a line of its
    // own, for code that ends in a comment. An error's stack knows the code by
    // the name it gives itself, not by the one Eval() is told.
    const std::string named = "\n//# sourceURL=phantom-script";
    std::string expression = code;
    while (!expression.empty() &&
           std::string_view(" \t\r\n;").find(expression.back()) !=
               std::string_view::npos)
      expression.pop_back();
    const bool compiled =
        context->Eval("(async (value) => (" + expression + "\n))" + named,
                      "phantom-script", 1, function, why) ||
        context->Eval("(async (value) => {" + code + "\n})" + named,
                      "phantom-script", 1, function, why);
    if (!compiled || !function || !function->IsFunction()) {
      ran(frame, id, false,
          why ? why->GetMessage().ToString() + " (line " +
                    std::to_string(why->GetLineNumber()) + ")"
              : std::string("The code cannot be run."));
    } else if (context->Eval(kRunner, "phantom-runner", 1, runner, why) &&
               runner && runner->IsFunction()) {
      const auto done = CefV8Value::CreateFunction(
          "done",
          new Native([frame, id](const CefV8ValueList &given, CefString &) {
            if (given.size() == 2) {
              const CefString text = given[1]->GetStringValue();
              if (text.length() > kLargest)
                ran(frame, id, false, "The result is too large.");
              else
                ran(frame, id, given[0]->GetBoolValue(), text);
            }
            return CefV8Value::CreateUndefined();
          }));
      runner->ExecuteFunction(nullptr,
                              {function, CefV8Value::CreateString(json), done});
    } else {
      ran(frame, id, false, "The page runs no scripts.");
    }
    context->Exit();
  }

  IMPLEMENT_REFCOUNTING(Scripts);
};

class ProcessApp : public CefApp {
public:
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override {
    return PhHelperScripts::handler();
  }

private:
  IMPLEMENT_REFCOUNTING(ProcessApp);
};

} // namespace

CefRefPtr<CefRenderProcessHandler> PhHelperScripts::handler() {
  static CefRefPtr<CefRenderProcessHandler> scripts(new Scripts);
  return scripts;
}

CefRefPtr<CefApp> PhHelperScripts::processApp() { return new ProcessApp; }
