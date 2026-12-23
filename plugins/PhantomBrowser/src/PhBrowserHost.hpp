#pragma once

#include <memory>
#include <string>

class PhArchive;
class PhBrowserPage;

// The browser program (helper/), run for all pages of this process: started
// with the first, ended a while after the last, and started again should it
// end by itself. A thread reads what it says and another writes what it is
// told, so that nobody here ever waits for it.
class PhBrowserHost {
public:
  static PhBrowserHost &instance();

  // Pages are held while they are in here.
  void add(std::shared_ptr<PhBrowserPage> page);
  void remove(const PhBrowserPage *page);
  // To the page's counterpart, if the program has it; `command` without its
  // page.
  void tell(const PhBrowserPage *page, PhArchive command);

  // Ends the program and the threads; before the module is unloaded.
  void shutdown();

  // The program's file; what is there when the plugin was built.
  static std::string program();

private:
  PhBrowserHost();
  ~PhBrowserHost();
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
