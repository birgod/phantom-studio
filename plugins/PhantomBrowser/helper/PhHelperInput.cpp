#include "PhHelperInput.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <vector>

namespace {

// A key by what it does: its number on Windows, which is what a page is told,
// and the number the machine's own keyboard gives it, which `code` is made of.
struct Key {
  std::string_view name;
  int windows;
  int native;
  char16_t character;
};

#if defined(_WIN32)
constexpr int nativeOf(int scan, int, int) { return (scan << 16) | 1; }
#elif defined(__APPLE__)
constexpr int nativeOf(int, int mac, int) { return mac; }
#else
constexpr int nativeOf(int, int, int x11) { return x11; }
#endif

// The characters of the arrows and their like are what macOS has for them.
constexpr Key kKeys[] = {
    {"left", 0x25, nativeOf(0x14B, 123, 113), 0xF702},
    {"up", 0x26, nativeOf(0x148, 126, 111), 0xF700},
    {"right", 0x27, nativeOf(0x14D, 124, 114), 0xF703},
    {"down", 0x28, nativeOf(0x150, 125, 116), 0xF701},
    {"home", 0x24, nativeOf(0x147, 115, 110), 0xF729},
    {"end", 0x23, nativeOf(0x14F, 119, 115), 0xF72B},
    {"erase", 0x08, nativeOf(0x0E, 51, 22), 0x08},
    {"delete", 0x2E, nativeOf(0x153, 117, 119), 0xF728},
    {"enter", 0x0D, nativeOf(0x1C, 36, 36), 0x0D},
    {"escape", 0x1B, nativeOf(0x01, 53, 9), 0x1B},
    {"tab", 0x09, nativeOf(0x0F, 48, 23), 0x09},
};

// JSON writes 1 for 1.0, and CEF reads that as no double at all.
float numberOf(CefRefPtr<CefDictionaryValue> how, const char *key) {
  return static_cast<float>(
      how->GetType(key) == VTYPE_INT ? how->GetInt(key) : how->GetDouble(key));
}

void press(CefRefPtr<CefBrowserHost> host, CefKeyEvent event,
           bool makesCharacter) {
  event.type = KEYEVENT_RAWKEYDOWN;
  host->SendKeyEvent(event);
  if (makesCharacter) {
    event.type = KEYEVENT_CHAR;
#if !defined(__APPLE__)
    // There it is the character that counts, not the key.
    event.windows_key_code = event.character;
#endif
    host->SendKeyEvent(event);
  }
}

void letGo(CefRefPtr<CefBrowserHost> host, CefKeyEvent event) {
  event.type = KEYEVENT_KEYUP;
  host->SendKeyEvent(event);
}

} // namespace

bool PhHelperInput::isInput(const std::string &what) {
  constexpr std::string_view kInput[] = {"pointer", "touch",  "key", "text",
                                         "compose", "select", "cut", "focus"};
  return std::ranges::find(kInput, what) != std::end(kInput);
}

void PhHelperInput::obey(const std::string &what,
                         CefRefPtr<CefDictionaryValue> how,
                         CefRefPtr<CefBrowser> browser, float scale) {
  const auto host = browser->GetHost();
  if (what == "pointer")
    pointer(how, host, scale);
  else if (what == "touch")
    touch(how, host, scale);
  else if (what == "key")
    key(how, host);
  else if (what == "text")
    text(how, host);
  else if (what == "compose")
    compose(how, host);
  else if (what == "focus")
    host->SetFocus(how->GetBool("on"));
  else if (const auto frame = browser->GetFocusedFrame())
    what == "select" ? frame->SelectAll() : frame->Delete();
}

void PhHelperInput::pointer(CefRefPtr<CefDictionaryValue> how,
                            CefRefPtr<CefBrowserHost> host, float scale) {
  const std::string phase = how->GetString("phase").ToString();
  CefMouseEvent event;
  event.x = static_cast<int>(std::floor(numberOf(how, "x") / scale));
  event.y = static_cast<int>(std::floor(numberOf(how, "y") / scale));
  event.modifiers = how->GetBool("held") ? EVENTFLAG_LEFT_MOUSE_BUTTON : 0;
  if (phase == "move" || phase == "leave") {
    host->SendMouseMoveEvent(event, phase == "leave");
  } else if (phase == "press" || phase == "release") {
    const bool released = phase == "release";
    // A page that has not seen it come there does not know what is under it.
    if (!released)
      host->SendMouseMoveEvent(event, false);
    event.modifiers = released ? 0 : EVENTFLAG_LEFT_MOUSE_BUTTON;
    host->SendMouseClickEvent(event, MBT_LEFT, released,
                              std::clamp(how->GetInt("clicks"), 1, 3));
  } else if (phase == "wheel") {
    // As far as browsers go for a notch.
    constexpr float kNotch = 100.0f;
    host->SendMouseWheelEvent(
        event, static_cast<int>(std::lround(numberOf(how, "dx") * kNotch)),
        static_cast<int>(std::lround(numberOf(how, "dy") * kNotch)));
  }
}

void PhHelperInput::touch(CefRefPtr<CefDictionaryValue> how,
                          CefRefPtr<CefBrowserHost> host, float scale) {
  const std::string phase = how->GetString("phase").ToString();
  CefTouchEvent event;
  event.id = how->GetInt("id");
  event.x = numberOf(how, "x") / scale;
  event.y = numberOf(how, "y") / scale;
  event.pointer_type = CEF_POINTER_TYPE_TOUCH;
  event.type = phase == "press"     ? CEF_TET_PRESSED
               : phase == "move"    ? CEF_TET_MOVED
               : phase == "release" ? CEF_TET_RELEASED
                                    : CEF_TET_CANCELLED;
  event.pressure = phase == "press" || phase == "move" ? 1.0f : 0.0f;
  host->SendTouchEvent(event);
}

void PhHelperInput::key(CefRefPtr<CefDictionaryValue> how,
                        CefRefPtr<CefBrowserHost> host) {
  const std::string name = how->GetString("key").ToString();
  const auto *found = std::ranges::find(kKeys, name, &Key::name);
  if (found == std::end(kKeys))
    return;
  CefKeyEvent event;
  event.windows_key_code = found->windows;
  event.native_key_code = found->native;
  event.character = event.unmodified_character = found->character;
  if (how->GetBool("select"))
    event.modifiers |= EVENTFLAG_SHIFT_DOWN;
  if (how->GetBool("word"))
#if defined(__APPLE__)
    event.modifiers |= EVENTFLAG_ALT_DOWN;
#else
    event.modifiers |= EVENTFLAG_CONTROL_DOWN;
#endif
  press(host, event, name == "enter");
  letGo(host, event);
}

void PhHelperInput::text(CefRefPtr<CefDictionaryValue> how,
                         CefRefPtr<CefBrowserHost> host) {
  const CefString typed = how->GetString("text");
  const std::u16string text = typed.ToString16();
  // A letter by its key, for a page that listens for those; what an input
  // method made, or was pasted, never had one.
  if (text.size() == 1 && text[0] >= 0x20 && text[0] < 0x7F) {
    const char16_t c = text[0];
    CefKeyEvent event;
    event.character = event.unmodified_character = c;
    const bool lower = c >= u'a' && c <= u'z';
    const bool upper = c >= u'A' && c <= u'Z';
    if (lower || upper || (c >= u'0' && c <= u'9') || c == u' ') {
      event.windows_key_code = lower ? c - 0x20 : c;
      if (upper)
        event.modifiers |= EVENTFLAG_SHIFT_DOWN;
      press(host, event, true);
      letGo(host, event);
      return;
    }
  }
  host->ImeCommitText(typed, CefRange::InvalidRange(), 0);
}

void PhHelperInput::compose(CefRefPtr<CefDictionaryValue> how,
                            CefRefPtr<CefBrowserHost> host) {
  const CefString text = how->GetString("text");
  if (text.empty()) {
    host->ImeCancelComposition();
    return;
  }
  const auto length = static_cast<uint32_t>(text.ToString16().size());
  // The cursor is counted in characters, and here a rare one is two.
  uint32_t at = length;
  if (const int cursor = how->GetInt("cursor"); cursor >= 0) {
    const std::u16string all = text.ToString16();
    at = 0;
    for (int i = 0; i < cursor && at < length; ++i)
      at += all[at] >= 0xD800 && all[at] < 0xDC00 && at + 1 < length ? 2 : 1;
  }
  CefCompositionUnderline underline;
  underline.range = CefRange(0, length);
  underline.color = 0xFF000000;
  underline.style = CEF_CUS_SOLID;
  host->ImeSetComposition(text, {underline}, CefRange::InvalidRange(),
                          CefRange(at, at));
}
