#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <new>

// What the browser program (helper/) and the plugin share of a page: its
// picture and its sound, in memory both have open. Neither ever waits for the
// other. Everything else goes over the program's stdin and stdout, a line of
// JSON at a time.
//
// The two are built together, so the layout has no version: the size and the
// magic number are only there to tell a block of something else.

// The site a project's own pages are on, for the browser: files of a folder
// (helper/PhProjectFiles.hpp). No server on the internet can have the name.
inline constexpr const char *kPhBrowserSite =
    "https://project.phantom.internal/";

// A page's picture at one size: three buffers of BGRA, premultiplied, top row
// first. One is written, one is read, and the finished one in between changes
// hands by a single exchange -- so the reader always gets a whole picture, and
// the newest there is. A page that is resized gets another block.
struct PhBrowserPicture {
  static constexpr uint32_t kMagic = 0x50424850; // "PHBP"
  static constexpr uint32_t kFresh = 4;
  static constexpr size_t kPixelsAt = 4096; // on a page of its own

  uint32_t magic = kMagic;
  int32_t width = 0;
  int32_t height = 0;
  // The buffer in between, and kFresh while the reader has not had it.
  std::atomic<uint32_t> between{1};
  uint32_t writing = 0; // the browser program's
  uint32_t reading = 2; // the plugin's

  static size_t frameBytes(int width, int height) {
    return static_cast<size_t>(width) * height * 4;
  }
  static size_t bytesFor(int width, int height) {
    return kPixelsAt + 3 * frameBytes(width, height);
  }
  static PhBrowserPicture *make(void *memory, int width, int height) {
    auto *picture = new (memory) PhBrowserPicture;
    picture->width = width;
    picture->height = height;
    return picture;
  }
  // The one in a block of `size` bytes; null when it holds none, or less than
  // it says.
  static PhBrowserPicture *in(void *memory, size_t size) {
    auto *picture = static_cast<PhBrowserPicture *>(memory);
    if (!memory || size < kPixelsAt || picture->magic != kMagic ||
        picture->width <= 0 || picture->height <= 0 ||
        size < bytesFor(picture->width, picture->height))
      return nullptr;
    return picture;
  }

  uint8_t *pixels(uint32_t buffer) {
    return reinterpret_cast<uint8_t *>(this) + kPixelsAt +
           buffer * frameBytes(width, height);
  }

  uint8_t *back() { return pixels(writing); }
  void publish() {
    writing =
        between.exchange(writing | kFresh, std::memory_order_acq_rel) & 3u;
  }

  // The newest picture, until the next call; null when there is none newer
  // than the last one given.
  const uint8_t *take() {
    if (!(between.load(std::memory_order_relaxed) & kFresh))
      return nullptr;
    reading = between.exchange(reading, std::memory_order_acq_rel) & 3u;
    return pixels(reading);
  }
};

// A page's sound: a ring of interleaved stereo, written by the browser program
// and read by the plugin. What does not fit is lost, which only happens when
// nobody reads.
struct PhBrowserSound {
  static constexpr uint32_t kMagic = 0x53424850; // "PHBS"
  static constexpr int kChannels = 2;
  static constexpr uint32_t kFrames = 1u << 15; // 0.7 s at 48 kHz

  uint32_t magic = kMagic;
  std::atomic<int32_t> sampleRate{0};
  // Frames since the start, never wrapped.
  std::atomic<uint64_t> written{0};
  std::atomic<uint64_t> read{0};
  float ring[kFrames * kChannels] = {};

  static PhBrowserSound *make(void *memory) {
    return new (memory) PhBrowserSound;
  }
  static PhBrowserSound *in(void *memory, size_t size) {
    auto *sound = static_cast<PhBrowserSound *>(memory);
    if (!memory || size < sizeof(PhBrowserSound) || sound->magic != kMagic)
      return nullptr;
    return sound;
  }

  // Planar in, as the browser has it. A single channel goes to both sides.
  void write(const float *const *channels, int channelCount, int frames) {
    if (channelCount <= 0)
      return;
    const uint64_t at = written.load(std::memory_order_relaxed);
    const uint64_t room = kFrames - (at - read.load(std::memory_order_acquire));
    const auto count =
        static_cast<uint32_t>(std::min<uint64_t>(room, std::max(frames, 0)));
    const float *left = channels[0];
    const float *right = channels[channelCount > 1 ? 1 : 0];
    for (uint32_t i = 0; i < count; ++i) {
      const size_t slot = ((at + i) % kFrames) * kChannels;
      ring[slot] = left[i];
      ring[slot + 1] = right[i];
    }
    written.store(at + count, std::memory_order_release);
  }

  // Interleaved stereo; returns the frames given.
  int take(float *out, int frames) {
    const uint64_t at = read.load(std::memory_order_relaxed);
    const uint64_t there = written.load(std::memory_order_acquire) - at;
    const auto count =
        static_cast<uint32_t>(std::min<uint64_t>(there, std::max(frames, 0)));
    for (uint32_t i = 0; i < count; ++i) {
      const size_t slot = ((at + i) % kFrames) * kChannels;
      out[static_cast<size_t>(i) * 2] = ring[slot];
      out[static_cast<size_t>(i) * 2 + 1] = ring[slot + 1];
    }
    read.store(at + count, std::memory_order_release);
    return static_cast<int>(count);
  }
};

static_assert(std::atomic<uint32_t>::is_always_lock_free &&
                  std::atomic<uint64_t>::is_always_lock_free,
              "a lock would be in one process only");
