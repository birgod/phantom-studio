#pragma once

#include "include/cef_app.h"
#include "include/cef_render_process_handler.h"

// Between JavaScript and the application. Pages run in processes of their own,
// so there are two halves: this one, in each of those, and PhHelperPage, which
// speaks with it by these messages.
namespace PhHelperScripts {

// To the page: [id, code, value]. From it: [id, ok, result or what went
// wrong]. A value is JSON everywhere, empty for none.
inline constexpr const char *kRun = "ph-run";
inline constexpr const char *kRan = "ph-ran";
// To the page's phantom.on(name) listeners: [name, value, whether it is kept].
inline constexpr const char *kSay = "ph-say";
// To the page: to say so once there is something of it to see. From it: there
// is.
inline constexpr const char *kWatch = "ph-watch";
inline constexpr const char *kDrawn = "ph-drawn";
// From the page, by phantom.send(name, value): [name, value].
inline constexpr const char *kMessage = "ph-message";

// Gives the main frame of every page `phantom`, and runs what is asked for.
CefRefPtr<CefRenderProcessHandler> handler();

// For a program that is only ever one of Chromium's own processes (macOS).
CefRefPtr<CefApp> processApp();

} // namespace PhHelperScripts
