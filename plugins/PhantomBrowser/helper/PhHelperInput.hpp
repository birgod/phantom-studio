#pragma once

#include <map>
#include <string>

#include "include/cef_browser.h"

// What the application's pointers and what is typed there do in a page. On the
// browser's UI thread.
class PhHelperInput {
public:
  // `scale` pixels of the picture, which a command counts in, are one of the
  // page's.
  static void obey(const std::string &what, CefRefPtr<CefDictionaryValue> how,
                   CefRefPtr<CefBrowser> browser, float scale);
  static bool isInput(const std::string &what);

private:
  static void pointer(CefRefPtr<CefDictionaryValue> how,
                      CefRefPtr<CefBrowserHost> host, float scale);
  static void touch(CefRefPtr<CefDictionaryValue> how,
                    CefRefPtr<CefBrowserHost> host, float scale);
  static void key(CefRefPtr<CefDictionaryValue> how,
                  CefRefPtr<CefBrowserHost> host);
  static void text(CefRefPtr<CefDictionaryValue> how,
                   CefRefPtr<CefBrowserHost> host);
  static void compose(CefRefPtr<CefDictionaryValue> how,
                      CefRefPtr<CefBrowserHost> host);
};
