#include "PhHelperPage.hpp"

#include "os/PhSharedMemory.hpp"
#include "PhHelperChannel.hpp"
#include "PhHelperInput.hpp"
#include "PhHelperPlatform.hpp"
#include "PhHelperScripts.hpp"
#include "PhProjectFiles.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "include/base/cef_callback.h"
#include "include/wrapper/cef_closure_task.h"
#include "include/wrapper/cef_helpers.h"

namespace {

std::filesystem::path pathOf(const std::string &utf8) {
  return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

// Long enough to know what it is about, and a line that stays one piece.
CefString shortened(const CefString &text) {
  std::u16string all = text.ToString16();
  if (all.size() > 500)
    all.resize(500);
  return all;
}

// JSON writes 1 for 1.0, and CEF reads that as no double at all.
double numberOf(CefRefPtr<CefDictionaryValue> how, const char *key) {
  return how->GetType(key) == VTYPE_INT ? how->GetInt(key)
                                        : how->GetDouble(key);
}

} // namespace

PhHelperPage::PhHelperPage(CefRefPtr<CefDictionaryValue> opened)
    : _id(opened->GetInt("page")) {}

PhHelperPage::~PhHelperPage() = default;

CefRefPtr<CefDictionaryValue> PhHelperPage::event(const char *what) const {
  auto event = CefDictionaryValue::Create();
  event->SetInt("page", _id);
  event->SetString("event", what);
  return event;
}

// Draws into the block it names from now on.
void PhHelperPage::draw(CefRefPtr<CefDictionaryValue> how) {
  std::string why;
  auto memory =
      PhSharedMemory::open(how->GetString("picture").ToString(), &why);
  auto *picture =
      memory ? PhBrowserPicture::in(memory->data(), memory->size()) : nullptr;
  if (!picture) {
    auto told = event("error");
    told->SetString("why", "Its picture's memory does not open: " + why);
    PhHelperChannel::send(told);
    return;
  }
  _pictureMemory = std::move(memory);
  _picture = picture;
  _generation = how->GetInt("generation");
  auto told = event("attached");
  told->SetInt("generation", _generation);
  PhHelperChannel::send(told);
  _scale = static_cast<float>(std::clamp(numberOf(how, "scale"), 0.1, 10.0));
}

void PhHelperPage::open(CefRefPtr<CefDictionaryValue> how) {
  CEF_REQUIRE_UI_THREAD();
  draw(how);
  if (!_picture)
    return;
  _soundMemory = PhSharedMemory::open(how->GetString("sound").ToString());
  if (_soundMemory)
    _sound = PhBrowserSound::in(_soundMemory->data(), _soundMemory->size());
  _soundRate = std::clamp(how->GetInt("soundRate"), 8000, 192000);

  CefWindowInfo window;
  window.SetAsWindowless(0);
  CefBrowserSettings settings;
  settings.windowless_frame_rate = std::max(1, how->GetInt("rate"));
  settings.background_color = how->GetBool("transparent")
                                  ? CefColorSetARGB(0, 0, 0, 0)
                                  : CefColorSetARGB(255, 255, 255, 255);
  // Nothing first: which folder a page may see goes by the browser's number,
  // and that is only there with the browser.
  _browser = CefBrowserHost::CreateBrowserSync(window, this, "about:blank",
                                               settings, nullptr, nullptr);
  if (!_browser) {
    auto told = event("error");
    told->SetString("why", "The browser could not make a page.");
    PhHelperChannel::send(told);
    return;
  }
  load(how);
}

void PhHelperPage::load(CefRefPtr<CefDictionaryValue> how) {
  if (!_browser)
    return;
  PhProjectFiles::setRoot(_browser->GetIdentifier(),
                          pathOf(how->GetString("root").ToString()));
  _url = how->GetString("url").ToString();
  _tries = 0;
  ++_attempt;
  // Scripts from here on are for that one.
  _arrived = false;
  _browser->GetMainFrame()->LoadURL(_url.empty() ? "about:blank" : _url);
}

void PhHelperPage::command(const std::string &what,
                           CefRefPtr<CefDictionaryValue> how) {
  CEF_REQUIRE_UI_THREAD();
  if (!_browser)
    return;
  if (PhHelperInput::isInput(what)) {
    PhHelperInput::obey(what, how, _browser, _scale);
  } else if (what == "run") {
    run(how);
  } else if (what == "say") {
    say(how);
  } else if (what == "back") {
    goBack();
  } else if (what == "forward") {
    step("forward");
  } else if (what == "load") {
    load(how);
  } else if (what == "reload") {
    _tries = 0;
    ++_attempt;
    _arrived = false;
    // One that did not load has nothing to load again.
    if (_failed || _crashed)
      _browser->GetMainFrame()->LoadURL(_url);
    else
      _browser->ReloadIgnoreCache();
  } else if (what == "size") {
    draw(how);
    _browser->GetHost()->NotifyScreenInfoChanged();
    _browser->GetHost()->WasResized();
    _browser->GetHost()->Invalidate(PET_VIEW);
  } else if (what == "rate") {
    _browser->GetHost()->SetWindowlessFrameRate(
        std::max(1, how->GetInt("rate")));
  }
}

void PhHelperPage::close() {
  CEF_REQUIRE_UI_THREAD();
  _closing = true;
  // The application lets go of the memory as soon as it has asked for this,
  // which is fine: it stays for as long as this has it open.
  if (_browser)
    _browser->GetHost()->CloseBrowser(true);
}

void PhHelperPage::unlinkMemory() {
  for (const auto *memory : {_pictureMemory.get(), _soundMemory.get()})
    if (memory)
      phHelperUnlink(memory->name());
}

void PhHelperPage::checkFiles() {
  if (_browser && !_closing &&
      PhProjectFiles::changed(_browser->GetIdentifier()))
    _browser->ReloadIgnoreCache();
}

// Picture --------------------------------------------------------------------

void PhHelperPage::GetViewRect(CefRefPtr<CefBrowser>, CefRect &rect) {
  // In the page's own pixels, which `scale` of the picture's make one of.
  const auto inPage = [this](int pixels) {
    return std::max(1, static_cast<int>(std::ceil(pixels / _scale - 0.001f)));
  };
  rect.Set(0, 0, inPage(_picture ? _picture->width : 1),
           inPage(_picture ? _picture->height : 1));
}

bool PhHelperPage::GetScreenInfo(CefRefPtr<CefBrowser> browser,
                                 CefScreenInfo &info) {
  CefRect rect;
  GetViewRect(browser, rect);
  info.Set(_scale, 32, 8, false, rect, rect);
  return true;
}

void PhHelperPage::OnPaint(CefRefPtr<CefBrowser>, PaintElementType type,
                           const RectList &, const void *buffer, int width,
                           int height) {
  if (!_picture)
    return;
  if (type == PET_POPUP) {
    const auto *from = static_cast<const uint8_t *>(buffer);
    _popup.assign(from, from + static_cast<size_t>(width) * height * 4);
    _popupWidth = width;
    _popupHeight = height;
    // On the page as it was drawn last; a page where nothing moves is not
    // drawn again for it.
    if (_popupShown &&
        _under.size() ==
            PhBrowserPicture::frameBytes(_picture->width, _picture->height)) {
      std::memcpy(_picture->back(), _under.data(), _under.size());
      publish();
    }
    return;
  }
  // The empty page a browser begins with, dark or white as the system is, is
  // nothing to show, nor is what a page is before it has drawn anything, which
  // comes too without a graphics card: there is no picture until then, or the
  // one there was.
  if (!_everDrawn)
    return;
  // Drawn before it was resized; another follows. A scale that does not divide
  // the size has the page a little larger than the picture.
  const int slack = static_cast<int>(std::ceil(_scale));
  if (width < _picture->width || width > _picture->width + slack ||
      height < _picture->height || height > _picture->height + slack)
    return;
  const auto *from = static_cast<const uint8_t *>(buffer);
  const size_t row = static_cast<size_t>(_picture->width) * 4;
  if (width == _picture->width) {
    std::memcpy(_picture->back(), from, row * _picture->height);
  } else {
    for (int y = 0; y < _picture->height; ++y)
      std::memcpy(_picture->back() + y * row,
                  from + static_cast<size_t>(y) * width * 4, row);
  }
  if (_popupShown)
    _under.assign(_picture->back(), _picture->back() + row * _picture->height);
  publish();
}

// The picture that has been drawn, with the list on it that is open.
void PhHelperPage::publish() {
  if (_popupShown && !_popup.empty()) {
    const int left = static_cast<int>(std::lround(_popupAt.x * _scale));
    const int top = static_cast<int>(std::lround(_popupAt.y * _scale));
    const int from = std::max(0, -left);
    const int count = std::min(_popupWidth, _picture->width - left) - from;
    for (int y = std::max(0, -top);
         count > 0 && y < _popupHeight && top + y < _picture->height; ++y)
      std::memcpy(
          _picture->back() +
              (static_cast<size_t>(top + y) * _picture->width + left + from) *
                  4,
          _popup.data() + (static_cast<size_t>(y) * _popupWidth + from) * 4,
          static_cast<size_t>(count) * 4);
  }
  _picture->publish();
  auto told = event("frame");
  told->SetInt("generation", _generation);
  PhHelperChannel::send(told);
}

void PhHelperPage::OnPopupShow(CefRefPtr<CefBrowser> browser, bool show) {
  _popupShown = show;
  _popup.clear();
  _under.clear();
  if (!show)
    _under.shrink_to_fit();
  // Drawn once more, to be kept, or to be without it.
  browser->GetHost()->Invalidate(PET_VIEW);
}

void PhHelperPage::OnPopupSize(CefRefPtr<CefBrowser>, const CefRect &rect) {
  _popupAt = rect;
}

// What is typed --------------------------------------------------------------

void PhHelperPage::OnVirtualKeyboardRequested(CefRefPtr<CefBrowser>,
                                              TextInputMode mode) {
  auto told = event("field");
  told->SetBool("on", mode != CEF_TEXT_INPUT_MODE_NONE);
  PhHelperChannel::send(told);
}

void PhHelperPage::OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>,
                                                const CefRange &,
                                                const RectList &bounds) {
  if (bounds.empty())
    return;
  const CefRect &at = bounds.back();
  auto told = event("caret");
  told->SetInt("x", static_cast<int>(std::lround(at.x * _scale)));
  told->SetInt("y", static_cast<int>(std::lround(at.y * _scale)));
  told->SetInt("width", static_cast<int>(std::lround(at.width * _scale)));
  told->SetInt("height", static_cast<int>(std::lround(at.height * _scale)));
  PhHelperChannel::send(told);
}

void PhHelperPage::OnTextSelectionChanged(CefRefPtr<CefBrowser>,
                                          const CefString &text,
                                          const CefRange &) {
  auto told = event("selected");
  told->SetString("text", text);
  PhHelperChannel::send(told);
}

// Scripts --------------------------------------------------------------------

bool PhHelperPage::isWanted(const std::string &url) const {
  return !url.starts_with("chrome-error:") &&
         (url != "about:blank" || _url == "about:blank");
}

void PhHelperPage::arrive() {
  _arrived = true;
  if (!_everDrawn)
    _browser->GetMainFrame()->SendProcessMessage(
        PID_RENDERER, CefProcessMessage::Create(PhHelperScripts::kWatch));
  for (const auto &[name, value] : _kept)
    tell(name, value, true);
  for (auto &how : std::exchange(_said, {}))
    say(how);
  for (auto &how : std::exchange(_waiting, {}))
    run(how);
}

void PhHelperPage::run(CefRefPtr<CefDictionaryValue> how) {
  if (!_arrived) {
    _waiting.push_back(how);
    return;
  }
  const int id = how->GetInt("id");
  auto message = CefProcessMessage::Create(PhHelperScripts::kRun);
  message->GetArgumentList()->SetInt(0, id);
  message->GetArgumentList()->SetString(1, how->GetString("code"));
  message->GetArgumentList()->SetString(2, how->GetString("value"));
  _running.insert(id);
  _browser->GetMainFrame()->SendProcessMessage(PID_RENDERER, message);
}

void PhHelperPage::say(CefRefPtr<CefDictionaryValue> how) {
  const std::string name = how->GetString("name").ToString();
  const bool keep = how->GetBool("keep");
  if (keep)
    _kept[name] = how->GetString("value");
  if (_arrived) {
    tell(name, how->GetString("value"), keep);
  } else if (!keep) {
    // As many as the application has waiting (PhBrowserPage::send).
    if (_said.size() >= 256)
      _said.erase(_said.begin());
    _said.push_back(how);
  }
}

void PhHelperPage::tell(const std::string &name, const CefString &value,
                        bool keep) {
  auto message = CefProcessMessage::Create(PhHelperScripts::kSay);
  message->GetArgumentList()->SetString(0, name);
  message->GetArgumentList()->SetString(1, value);
  message->GetArgumentList()->SetBool(2, keep);
  _browser->GetMainFrame()->SendProcessMessage(PID_RENDERER, message);
}

void PhHelperPage::goBack() {
  // The first there was is the empty one it began with (open()).
  class Before : public CefNavigationEntryVisitor {
  public:
    explicit Before(std::string &url) : _url(url) {}
    bool Visit(CefRefPtr<CefNavigationEntry> entry, bool current, int,
               int) override {
      if (current)
        return false;
      _url = entry->GetURL().ToString();
      return true;
    }

  private:
    std::string &_url;
    IMPLEMENT_REFCOUNTING(Before);
  };
  std::string before;
  _browser->GetHost()->GetNavigationEntries(new Before(before), false);
  if (!before.empty() && before != "about:blank")
    step("back");
}

void PhHelperPage::step(const char *where) {
  // As a page does it: a browser's own button passes over what was left without
  // a click, which is how a script or a node goes from page to page.
  const auto frame = _browser->GetMainFrame();
  frame->ExecuteJavaScript(std::string("history.") + where + "()",
                           frame->GetURL(), 0);
}

void PhHelperPage::ran(int id, bool ok, const CefString &text) {
  // One that a page left behind has been answered already.
  if (_running.erase(id) == 0)
    return;
  auto told = event("ran");
  told->SetInt("id", id);
  told->SetBool("ok", ok);
  told->SetString("text", text);
  PhHelperChannel::send(told);
}

bool PhHelperPage::OnProcessMessageReceived(
    CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefProcessId,
    CefRefPtr<CefProcessMessage> message) {
  const auto arguments = message->GetArgumentList();
  if (message->GetName() == PhHelperScripts::kRan) {
    ran(arguments->GetInt(0), arguments->GetBool(1), arguments->GetString(2));
    return true;
  }
  if (message->GetName() == PhHelperScripts::kDrawn) {
    // Drawn before word of it came, and maybe not again.
    if (!std::exchange(_everDrawn, true))
      _browser->GetHost()->Invalidate(PET_VIEW);
    return true;
  }
  if (message->GetName() == PhHelperScripts::kMessage) {
    auto told = event("message");
    told->SetString("name", arguments->GetString(0));
    told->SetString("value", arguments->GetString(1));
    PhHelperChannel::send(told);
    return true;
  }
  return false;
}

// Sound ----------------------------------------------------------------------

bool PhHelperPage::GetAudioParameters(CefRefPtr<CefBrowser>,
                                      CefAudioParameters &params) {
  params.channel_layout = CEF_CHANNEL_LAYOUT_STEREO;
  params.sample_rate = _soundRate;
  params.frames_per_buffer = _soundRate / 100;
  return _sound != nullptr;
}

void PhHelperPage::OnAudioStreamStarted(CefRefPtr<CefBrowser>,
                                        const CefAudioParameters &params, int) {
  _sound->sampleRate = params.sample_rate;
}

void PhHelperPage::OnAudioStreamPacket(CefRefPtr<CefBrowser>,
                                       const float **data, int frames,
                                       int64_t) {
  _sound->write(data, PhBrowserSound::kChannels, frames);
  PhHelperChannel::send(event("sound"));
}

// What it is doing -----------------------------------------------------------

void PhHelperPage::OnAfterCreated(CefRefPtr<CefBrowser> browser) {
  _browser = browser;
}

void PhHelperPage::OnBeforeClose(CefRefPtr<CefBrowser> browser) {
  PhProjectFiles::forget(browser->GetIdentifier());
  _browser = nullptr;
  PhHelperChannel::send(event("closed"));
}

void PhHelperPage::OnLoadingStateChange(CefRefPtr<CefBrowser>, bool loading,
                                        bool, bool) {
  if (loading)
    _failed = _crashed = false;
  auto told = event("loading");
  told->SetBool("loading", loading);
  PhHelperChannel::send(told);
  // To another place of the same page: nothing started, and it is there.
  if (!loading && !_arrived && !_failed && _browser &&
      isWanted(_browser->GetMainFrame()->GetURL().ToString()))
    arrive();
}

void PhHelperPage::OnLoadStart(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                               TransitionType) {
  if (!frame->IsMain())
    return;
  // Another page: the one before has taken along what it was still at.
  for (const int id : std::set<int>(_running))
    ran(id, false, "The page was left before it was done.");
  auto told = event("field");
  told->SetBool("on", false);
  PhHelperChannel::send(told);
  if (isWanted(frame->GetURL().ToString()))
    arrive();
}

void PhHelperPage::OnLoadEnd(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                             int httpStatus) {
  if (!frame->IsMain() || _failed ||
      frame->GetURL().ToString() == "about:blank")
    return;
  _tries = 0;
  auto told = event("loaded");
  told->SetInt("status", httpStatus);
  PhHelperChannel::send(told);
}

void PhHelperPage::OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                               ErrorCode code, const CefString &text,
                               const CefString &url) {
  // Aborted is another address having been asked for before this one was there.
  if (!frame->IsMain() || code == ERR_ABORTED)
    return;
  _failed = true;
  auto told = event("failed");
  told->SetString("why", text);
  told->SetString("url", shortened(url));
  PhHelperChannel::send(told);
  // The network may only be on its way: a machine that starts a show by itself
  // is often there before it.
  tryAgain();
}

void PhHelperPage::tryAgain() {
  const int64_t delay = 1000ll << std::min(_tries++, 5);
  CefPostDelayedTask(
      TID_UI,
      base::BindOnce(
          [](CefRefPtr<PhHelperPage> page, int attempt) {
            if (page->_browser && !page->_closing &&
                page->_attempt == attempt && (page->_failed || page->_crashed))
              page->_browser->GetMainFrame()->LoadURL(page->_url);
          },
          CefRefPtr<PhHelperPage>(this), _attempt),
      delay);
}

void PhHelperPage::OnAddressChange(CefRefPtr<CefBrowser>,
                                   CefRefPtr<CefFrame> frame,
                                   const CefString &url) {
  if (!frame->IsMain())
    return;
  auto told = event("address");
  told->SetString("url", shortened(url));
  PhHelperChannel::send(told);
}

void PhHelperPage::OnTitleChange(CefRefPtr<CefBrowser>,
                                 const CefString &title) {
  auto told = event("title");
  told->SetString("title", shortened(title));
  PhHelperChannel::send(told);
}

bool PhHelperPage::OnConsoleMessage(CefRefPtr<CefBrowser>,
                                    cef_log_severity_t level,
                                    const CefString &message,
                                    const CefString &source, int line) {
  if (level < LOGSEVERITY_WARNING)
    return false;
  auto told = event("console");
  told->SetBool("error", level >= LOGSEVERITY_ERROR);
  told->SetString("text", shortened(message));
  told->SetString("source", shortened(source));
  told->SetInt("line", line);
  PhHelperChannel::send(told);
  return false;
}

void PhHelperPage::OnRenderProcessTerminated(CefRefPtr<CefBrowser>,
                                             TerminationStatus, int,
                                             const CefString &) {
  if (_closing)
    return;
  _crashed = true;
  _arrived = false;
  for (const int id : std::set<int>(_running))
    ran(id, false, "The page ended unexpectedly.");
  PhHelperChannel::send(event("crashed"));
  tryAgain();
}

// Nobody is there ------------------------------------------------------------

bool PhHelperPage::OnBeforePopup(CefRefPtr<CefBrowser> browser,
                                 CefRefPtr<CefFrame>, int, const CefString &url,
                                 const CefString &,
                                 CefLifeSpanHandler::WindowOpenDisposition,
                                 bool byHand, const CefPopupFeatures &,
                                 CefWindowInfo &, CefRefPtr<CefClient> &,
                                 CefBrowserSettings &,
                                 CefRefPtr<CefDictionaryValue> &, bool *) {
  // A link to a new window opens here; an advertisement by itself does not.
  if (byHand && !url.empty())
    browser->GetMainFrame()->LoadURL(url);
  return true;
}

bool PhHelperPage::OnJSDialog(CefRefPtr<CefBrowser>, const CefString &,
                              JSDialogType, const CefString &,
                              const CefString &, CefRefPtr<CefJSDialogCallback>,
                              bool &suppress) {
  suppress = true;
  return false;
}

bool PhHelperPage::OnBeforeUnloadDialog(
    CefRefPtr<CefBrowser>, const CefString &, bool,
    CefRefPtr<CefJSDialogCallback> callback) {
  callback->Continue(true, CefString());
  return true;
}

bool PhHelperPage::OnFileDialog(CefRefPtr<CefBrowser>, FileDialogMode,
                                const CefString &, const CefString &,
                                const std::vector<CefString> &,
                                const std::vector<CefString> &,
                                const std::vector<CefString> &,
                                CefRefPtr<CefFileDialogCallback> callback) {
  callback->Cancel();
  return true;
}

void PhHelperPage::OnBeforeContextMenu(CefRefPtr<CefBrowser>,
                                       CefRefPtr<CefFrame>,
                                       CefRefPtr<CefContextMenuParams>,
                                       CefRefPtr<CefMenuModel> menu) {
  menu->Clear();
}
