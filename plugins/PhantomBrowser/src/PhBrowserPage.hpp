#pragma once

#include <core/PhDiagnostic.hpp>
#include <math/PhRect.hpp>
#include <media/PhMediaSource.hpp>
#include "PhBrowserAddress.hpp"

#include <functional>
#include <future>
#include <memory>
#include <string>

class PhArchive;

// What some JavaScript came to: its result as JSON, or what went wrong.
struct PhBrowserAnswer {
  bool ok = false;
  std::string text;
};

// What a page said with phantom.send(name, value).
struct PhBrowserMessage {
  std::string name;
  std::string value; // JSON; empty for none
};

// A web page as a media source: the plugin's side of one page in the browser
// program (PhBrowserHost). Its picture comes out of shared memory on a thread
// of its own, and its sound goes into the mixer from there, once however many
// show the page.
//
// Any thread.
class PhBrowserPage : public PhMediaSource,
                      public std::enable_shared_from_this<PhBrowserPage> {
public:
  struct Settings {
    PhBrowserAddress address;
    int width = 1920;
    int height = 1080;
    // Pixels of the picture to one of the page's: at 2 it is laid out as on a
    // screen half the size, and drawn twice as fine.
    float scale = 1.0f;
    float rate = 60.0f; // pictures a second at most
    bool transparent = false;
  };
  // What it does now, said when it changes. From any thread, never after
  // stopTelling().
  struct State {
    PhDiagnostic status;
    std::string title;
    std::string address;
    bool loading = false;
  };
  struct Listener {
    std::function<void(const State &)> state;
    std::function<void(PhBrowserMessage)> message;
  };

  PhBrowserPage(Settings settings, Listener listener);
  ~PhBrowserPage() override;

  void setSettings(const Settings &settings);
  void reload();
  void stopTelling();
  State state() const;

  // Where its sound goes. A bus of its own comes before the one whoever shows
  // it asks for (PhMediaSource::setAudioBus).
  void setSound(const std::string &bus, float volume, bool mute);

  // Runs JavaScript in the page, once it is there. `json` is what the code has
  // as `value`; empty for none. Answered in any case, from another thread --
  // unless the page is closed first, which breaks the promise.
  std::future<PhBrowserAnswer> run(const std::string &code,
                                   const std::string &json);

  // Tells the page's phantom.on(name) listeners. `json` as above. One that is
  // kept is there for every page from here on, and only the newest of a name:
  // a page that is loaded again, or another, is told it as it comes. The
  // others are each told once, in order, to the page there is.
  void send(const std::string &name, const std::string &json, bool keep);

  void goBack();
  void goForward();
  // To the address of the settings, wherever its links have led.
  void goHome();

  // ── A hand at it ───────────────────────────────────────────────────────
  // One command of PhHelperInput; lost while there is no page.
  void input(PhArchive command);
  struct Typing {
    // Whether what is typed has somewhere to go: a field has the focus.
    bool wanted = false;
    // Of what an input method composes, in the picture's pixels; empty when it
    // is not known.
    PhRectf caret{0.0f, 0.0f, 0.0f, 0.0f};
    std::string selected;
  };
  Typing typing() const;

  // ── PhMediaSource ──────────────────────────────────────────────────────
  bool open() override;
  void close() override;
  bool isOpen() const override;
  uint64_t frameCount() const override;
  PhVideoFrame acquireFrame() override;
  void setAudioBus(const std::string &bus) override;

  // ── PhBrowserHost ──────────────────────────────────────────────────────
  // The browser program is there, or there again: the command that opens the
  // page in it. An empty object when its memory cannot be made.
  PhArchive opening(int id);
  // What it said about this page.
  void hear(const PhArchive &event);
  // What there is to say while the program is not there.
  void waitFor(const PhDiagnostic &why);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// BGRA with its colours multiplied by the alpha, as a browser draws, into RGBA
// without: what a texture is. `opaque` when there is no alpha to go by.
void phBrowserPixels(const uint8_t *from, uint8_t *to, size_t pixels,
                     bool opaque);
