#pragma once

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "../src/PhBrowserSurface.hpp"
#include "include/cef_client.h"

class PhSharedMemory;

// One page of the application: a browser without a window, whose picture and
// sound go into the memory the application made for them.
//
// On the browser's UI thread, but for the sound, which has a thread of its
// own.
class PhHelperPage : public CefClient,
                     public CefAudioHandler,
                     public CefContextMenuHandler,
                     public CefDialogHandler,
                     public CefDisplayHandler,
                     public CefJSDialogHandler,
                     public CefLifeSpanHandler,
                     public CefLoadHandler,
                     public CefRenderHandler,
                     public CefRequestHandler {
public:
  explicit PhHelperPage(CefRefPtr<CefDictionaryValue> opened);
  ~PhHelperPage() override;

  void open(CefRefPtr<CefDictionaryValue> how);
  void command(const std::string &what, CefRefPtr<CefDictionaryValue> how);
  void close();
  // The application has gone, perhaps without tidying up.
  void unlinkMemory();
  // Loads the page anew once a file of the project it shows has changed.
  void checkFiles();

  CefRefPtr<CefAudioHandler> GetAudioHandler() override { return this; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override {
    return this;
  }
  CefRefPtr<CefDialogHandler> GetDialogHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefRenderHandler> GetRenderHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }

  // Picture
  void GetViewRect(CefRefPtr<CefBrowser>, CefRect &rect) override;
  bool GetScreenInfo(CefRefPtr<CefBrowser>, CefScreenInfo &info) override;
  void OnPaint(CefRefPtr<CefBrowser>, PaintElementType type, const RectList &,
               const void *buffer, int width, int height) override;
  // The list of a <select>, a calendar: a picture of its own, over the page's.
  void OnPopupShow(CefRefPtr<CefBrowser> browser, bool show) override;
  void OnPopupSize(CefRefPtr<CefBrowser>, const CefRect &rect) override;

  // What is typed
  void OnVirtualKeyboardRequested(CefRefPtr<CefBrowser>,
                                  TextInputMode mode) override;
  void OnImeCompositionRangeChanged(CefRefPtr<CefBrowser>, const CefRange &,
                                    const RectList &bounds) override;
  void OnTextSelectionChanged(CefRefPtr<CefBrowser>, const CefString &text,
                              const CefRange &) override;

  // Sound
  bool GetAudioParameters(CefRefPtr<CefBrowser>,
                          CefAudioParameters &params) override;
  void OnAudioStreamStarted(CefRefPtr<CefBrowser>,
                            const CefAudioParameters &params,
                            int channels) override;
  void OnAudioStreamPacket(CefRefPtr<CefBrowser>, const float **data,
                           int frames, int64_t pts) override;
  void OnAudioStreamStopped(CefRefPtr<CefBrowser>) override {}
  void OnAudioStreamError(CefRefPtr<CefBrowser>, const CefString &) override {}

  // What it is doing
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override;
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override;
  void OnLoadingStateChange(CefRefPtr<CefBrowser>, bool loading, bool,
                            bool) override;
  void OnLoadStart(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                   TransitionType) override;
  void OnLoadEnd(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                 int httpStatus) override;
  void OnLoadError(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                   ErrorCode code, const CefString &text,
                   const CefString &url) override;
  void OnAddressChange(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame,
                       const CefString &url) override;
  void OnTitleChange(CefRefPtr<CefBrowser>, const CefString &title) override;
  bool OnConsoleMessage(CefRefPtr<CefBrowser>, cef_log_severity_t level,
                        const CefString &message, const CefString &source,
                        int line) override;
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>, TerminationStatus,
                                 int code, const CefString &text) override;

  // Scripts (PhHelperScripts)
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
                                CefProcessId,
                                CefRefPtr<CefProcessMessage> message) override;

  // What would open a window, or wait for somebody to answer. Nobody is there.
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame>, int,
                     const CefString &url, const CefString &,
                     CefLifeSpanHandler::WindowOpenDisposition, bool,
                     const CefPopupFeatures &, CefWindowInfo &,
                     CefRefPtr<CefClient> &, CefBrowserSettings &,
                     CefRefPtr<CefDictionaryValue> &, bool *) override;
  bool OnJSDialog(CefRefPtr<CefBrowser>, const CefString &, JSDialogType type,
                  const CefString &, const CefString &,
                  CefRefPtr<CefJSDialogCallback>, bool &suppress) override;
  bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser>, const CefString &, bool,
                            CefRefPtr<CefJSDialogCallback> callback) override;
  bool OnFileDialog(CefRefPtr<CefBrowser>, FileDialogMode, const CefString &,
                    const CefString &, const std::vector<CefString> &,
                    const std::vector<CefString> &,
                    const std::vector<CefString> &,
                    CefRefPtr<CefFileDialogCallback> callback) override;
  void OnBeforeContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
                           CefRefPtr<CefContextMenuParams>,
                           CefRefPtr<CefMenuModel> menu) override;

private:
  CefRefPtr<CefDictionaryValue> event(const char *what) const;
  void draw(CefRefPtr<CefDictionaryValue> how);
  void load(CefRefPtr<CefDictionaryValue> how);
  void publish();
  // The page asked for is there, for scripts: those that waited are run.
  void arrive();
  bool isWanted(const std::string &url) const;
  void run(CefRefPtr<CefDictionaryValue> how);
  void say(CefRefPtr<CefDictionaryValue> how);
  void tell(const std::string &name, const CefString &value, bool keep);
  void goBack();
  void step(const char *where);
  void ran(int id, bool ok, const CefString &text);
  // Loads the page again later, longer after every time in a row it had to.
  void tryAgain();

  int _id;
  CefRefPtr<CefBrowser> _browser;
  bool _closing = false;

  std::unique_ptr<PhSharedMemory> _pictureMemory;
  PhBrowserPicture *_picture = nullptr;
  int _generation = 0; // which picture block, for the application to know
  float _scale = 1.0f;

  // While a list is open: where, its own picture, and the page's without it.
  bool _popupShown = false;
  CefRect _popupAt; // in the page's own pixels
  std::vector<uint8_t> _popup;
  int _popupWidth = 0;
  int _popupHeight = 0;
  std::vector<uint8_t> _under;

  std::unique_ptr<PhSharedMemory> _soundMemory;
  PhBrowserSound *_sound = nullptr;
  int _soundRate = 48000;

  std::string _url;
  bool _failed = false;
  bool _crashed = false;
  int _tries = 0;   // in a row
  int _attempt = 0; // which load a try that waits is for

  bool _arrived = false;
  bool _everArrived = false; // any page, in this browser
  std::vector<CefRefPtr<CefDictionaryValue>> _waiting; // scripts, for a page
  // What every page is told as it comes, and what waits to be told once.
  std::map<std::string, CefString> _kept;
  std::vector<CefRefPtr<CefDictionaryValue>> _said;
  std::set<int> _running; // those the page has, by their numbers

  IMPLEMENT_REFCOUNTING(PhHelperPage);
};
