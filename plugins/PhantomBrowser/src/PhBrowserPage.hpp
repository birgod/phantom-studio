#pragma once

#include <core/PhDiagnostic.hpp>
#include <media/PhMediaSource.hpp>
#include "PhBrowserAddress.hpp"

#include <functional>
#include <memory>
#include <string>

class PhArchive;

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
  using Listener = std::function<void(const State &)>;

  PhBrowserPage(Settings settings, Listener listener);
  ~PhBrowserPage() override;

  void setSettings(const Settings &settings);
  void reload();
  void stopTelling();
  State state() const;

  // Where its sound goes. A bus of its own comes before the one whoever shows
  // it asks for (PhMediaSource::setAudioBus).
  void setSound(const std::string &bus, float volume, bool mute);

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
