#include "PhHelperPage.hpp"

#include "os/PhSharedMemory.hpp"
#include "PhHelperChannel.hpp"
#include "PhHelperPlatform.hpp"
#include "PhProjectFiles.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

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
  _browser->GetMainFrame()->LoadURL(_url.empty() ? "about:blank" : _url);
}

void PhHelperPage::command(const std::string &what,
                           CefRefPtr<CefDictionaryValue> how) {
  CEF_REQUIRE_UI_THREAD();
  if (!_browser)
    return;
  if (what == "load") {
    load(how);
  } else if (what == "reload") {
    _tries = 0;
    ++_attempt;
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
  if (type != PET_VIEW || !_picture)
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
  _picture->publish();
  auto told = event("frame");
  told->SetInt("generation", _generation);
  PhHelperChannel::send(told);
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
