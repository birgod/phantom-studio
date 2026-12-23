#pragma once

#include <functional>
#include <string>

#include "include/cef_values.h"

// The line to the application that runs this program: a JSON object a line,
// commands in on stdin, events out on stdout.
//
// It takes both for itself. Chromium's own processes inherit what this one
// has, and write there: with stdin and stdout in their hands their messages
// would mix with the events, and the application would not notice this program
// die while one of them was left.
class PhHelperChannel {
public:
  // First of all, before anything is started.
  static void claim();

  static void send(CefRefPtr<CefDictionaryValue> event);
  // Calls `command` on a thread of its own with every line, and `closed` once
  // the application is gone or has closed the line.
  static void listen(std::function<void(CefRefPtr<CefDictionaryValue>)> command,
                     std::function<void()> closed);
};
