// The program web pages run in: Chromium, by way of CEF, started by the plugin
// once a project shows a page. Out of the application's own process, because a
// page can take its browser down with it, because Chromium wants the main
// thread, the signals and the memory allocator of its process for itself, and
// because it can be started only once in the life of one.
//
// Chromium starts this same program again for its own processes (one for each
// site, one for the GPU, ...).
//
//   PhBrowserHelper --ph-profile=<folder>
//
// Commands in, a JSON object a line: open, load, reload, size, rate, close,
// run, and what a hand does there (PhHelperInput). Events out: ready, unusable,
// and for each page attached, frame, sound, loading, loaded, failed, error,
// address, title, console, crashed, closed, field, caret, selected, ran,
// message. It ends when its stdin does.

#include "PhHelperChannel.hpp"
#include "PhHelperPage.hpp"
#include "PhHelperPlatform.hpp"
#include "PhHelperScripts.hpp"
#include "PhProjectFiles.hpp"

#include <cstdlib>
#include <filesystem>
#include <map>

#include "include/base/cef_callback.h"
#include "include/cef_app.h"
#include "include/cef_command_line.h"
#include "include/cef_parser.h"
#include "include/wrapper/cef_closure_task.h"

namespace {

std::map<int, CefRefPtr<PhHelperPage>> pages; // UI thread
bool quitting = false;

void quitWhenEmpty() {
  if (quitting && pages.empty())
    CefQuitMessageLoop();
}

void obey(CefRefPtr<CefDictionaryValue> how) {
  const std::string what = how->GetString("do").ToString();
  const int id = how->GetInt("page");
  const auto page = pages.find(id);
  if (what == "open") {
    if (page != pages.end())
      return;
    CefRefPtr<PhHelperPage> opened = new PhHelperPage(how);
    pages[id] = opened;
    opened->open(how);
  } else if (page == pages.end()) {
    return;
  } else if (what == "close") {
    // On its way out; the number is free for another at once.
    CefRefPtr<PhHelperPage> closing = page->second;
    pages.erase(page);
    closing->close();
    quitWhenEmpty();
  } else {
    page->second->command(what, how);
  }
}

void quit() {
  quitting = true;
  auto closing = std::move(pages);
  pages.clear();
  for (auto &[id, page] : closing) {
    page->unlinkMemory();
    page->close();
  }
  // Not waited for beyond this: the application has gone, or will not wait.
  CefPostDelayedTask(TID_UI, base::BindOnce(&quitWhenEmpty), 100);
}

void checkFiles() {
  for (auto &[id, page] : pages)
    page->checkFiles();
  CefPostDelayedTask(TID_UI, base::BindOnce(&checkFiles), 500);
}

class App : public CefApp, public CefBrowserProcessHandler {
public:
  explicit App(bool sandbox) : _sandbox(sandbox) {}

  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override {
    return this;
  }
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override {
    return PhHelperScripts::handler();
  }

  void OnBeforeCommandLineProcessing(const CefString &process,
                                     CefRefPtr<CefCommandLine> line) override {
    if (!process.empty())
      return;
    // Nobody clicks into a page on a stage before its video may start.
    line->AppendSwitchWithValue("autoplay-policy", "no-user-gesture-required");
    // Out of sight is what every page here is.
    line->AppendSwitch("disable-background-timer-throttling");
    line->AppendSwitch("disable-renderer-backgrounding");
    line->AppendSwitch("disable-backgrounding-occluded-windows");
    // Whether a screen can be touched is seen in the application, not here.
    line->AppendSwitchWithValue("touch-events", "enabled");
    // A page that is gone back to is loaded, rather than taken out of a drawer
    // with what it was told then.
    // Media keys belong to whoever is at the machine, and the password store to
    // the user, who would be asked to unlock it.
    line->AppendSwitchWithValue("disable-features",
                                "HardwareMediaKeyHandling,BackForwardCache");
    line->AppendSwitchWithValue("password-store", "basic");
    line->AppendSwitch("use-mock-keychain");
    // As on a machine without a graphics card, for whoever works on this.
    if (std::getenv("PH_BROWSER_NO_GPU")) {
      line->AppendSwitch("disable-gpu");
      line->AppendSwitch("disable-gpu-compositing");
    }
    phHelperSwitches(line);
  }

  void OnContextInitialized() override {
    CefURLParts site;
    CefParseURL(kPhBrowserSite, site);
    CefRegisterSchemeHandlerFactory("https", CefString(&site.host),
                                    PhProjectFiles::factory());
    checkFiles();
    PhHelperChannel::listen(
        [](CefRefPtr<CefDictionaryValue> how) {
          CefPostTask(TID_UI, base::BindOnce(&obey, how));
        },
        [] { CefPostTask(TID_UI, base::BindOnce(&quit)); });
    auto ready = CefDictionaryValue::Create();
    ready->SetString("event", "ready");
    ready->SetBool("sandbox", _sandbox);
    PhHelperChannel::send(ready);
  }

private:
  bool _sandbox;

  IMPLEMENT_REFCOUNTING(App);
};

} // namespace

int phHelperMain(const CefMainArgs &args, CefRefPtr<CefCommandLine> line,
                 bool sandbox, void *windowsSandbox) {
  CefRefPtr<App> app(new App(sandbox));
  if (const int code = CefExecuteProcess(args, app, windowsSandbox); code >= 0)
    return code; // it was one of Chromium's own

  PhHelperChannel::claim();
  const auto unusable = [](const char *why) {
    auto event = CefDictionaryValue::Create();
    event->SetString("event", "unusable");
    event->SetString("why", why);
    PhHelperChannel::send(event);
    return 1;
  };

  // A profile (cookies, what pages have stored) belongs to one browser at a
  // time, and there can be two of these: the editor, and the project it runs.
  // The second gets another one.
  const std::string wanted = line->GetSwitchValue("ph-profile").ToString();
  const std::filesystem::path profiles(
      std::u8string(wanted.begin(), wanted.end()));
  std::filesystem::path profile;
  for (int i = 1; i <= 16 && profile.empty(); ++i) {
    auto candidate = profiles / ("profile-" + std::to_string(i));
    std::error_code error;
    std::filesystem::create_directories(candidate, error);
    if (!error && phHelperLock(candidate / "in-use"))
      profile = std::move(candidate);
  }
  if (profile.empty())
    return unusable("There is no folder for the browser to keep its files in.");
  const auto text = [](const std::filesystem::path &path) {
    const auto utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
  };

  CefSettings settings;
  settings.windowless_rendering_enabled = true;
  settings.no_sandbox = !sandbox;
  settings.persist_session_cookies = true;
  settings.log_severity = LOGSEVERITY_WARNING;
  // What the switches of the line would do is not for a project to say.
  settings.command_line_args_disabled = true;
  CefString(&settings.root_cache_path) = text(profile);
  CefString(&settings.cache_path) = text(profile);
  CefString(&settings.log_file) = text(profile / "browser.log");

  if (!CefInitialize(args, settings, app, windowsSandbox))
    return unusable("Chromium did not start.");
  CefRunMessageLoop();
  CefShutdown();
  return 0;
}
