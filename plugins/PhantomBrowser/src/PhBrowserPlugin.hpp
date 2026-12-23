#pragma once

#include <plugin/PhPlugin.hpp>

// PhantomBrowser: web pages as media. The asset is a reflected type, there as
// soon as the module is loaded; what the module itself starts is the browser
// program, once a page is shown.
class PhBrowserPlugin : public PhPlugin {
public:
  bool initialize() override;
  void finalize() override;
};
