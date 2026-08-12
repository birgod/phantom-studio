#include "PhHapCodec.hpp"
#include "PhHapFormat.hpp"
#include <PhLog.hpp>
#include <PhReflection.hpp>
#include <PhThread.hpp>
#include <condition_variable>
#include <cstring>
#include <hap.h>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace {

// ---------------------------------------------------------------------------
// Chunk workers
// ---------------------------------------------------------------------------

// HAP frames may be split into chunks that decompress independently -- the
// whole reason the format asks for a callback instead of just doing the work.
// The threads are kept alive between frames: at 60 fps, creating them per frame
// would cost more than the decompression they are there to spread.
class ChunkWorkers {
public:
  ~ChunkWorkers() { stop(); }

  // Run work(context, i) for i in [0, count), returning once all are done.
  void run(HapDecodeWorkFunction work, void *context, unsigned int count) {
    if (count <= 1) {
      for (unsigned int i = 0; i < count; ++i)
        work(context, i);
      return;
    }

    ensureStarted(count);

    {
      std::lock_guard lock(_mutex);
      _work = work;
      _context = context;
      _count = count;
      _next = 0;
      _done = 0;
      ++_generation;
    }
    _wake.notify_all();

    // The calling thread takes chunks too, so a frame is never waiting on a
    // worker for work it could have done itself.
    drain();

    // Cleared under the lock: a worker that has not yet returned from drain()
    // still reads _work to decide there is nothing left to do.
    std::unique_lock lock(_mutex);
    _finished.wait(lock, [this] { return _done == _count; });
    _work = nullptr;
  }

private:
  void ensureStarted(unsigned int count) {
    const unsigned int hardware = std::max(1u, PhThread::hardwareConcurrency());
    // One fewer than the chunks, because the calling thread is one of them.
    const size_t wanted = std::min<size_t>(count - 1, hardware);
    if (_threads.size() >= wanted)
      return;

    while (_threads.size() < wanted) {
      _threads.emplace_back([this](std::stop_token stopToken) {
        PhThread::setCurrentThreadName("HapChunk");
        uint64_t seen = 0;
        while (!stopToken.stop_requested()) {
          {
            std::unique_lock lock(_mutex);
            _wake.wait(lock, stopToken,
                       [this, seen] { return _generation != seen; });
            if (stopToken.stop_requested())
              return;
            seen = _generation;
          }
          drain();
        }
      });
    }
  }

  // Claim chunks until there are none left, then report what was completed.
  void drain() {
    for (;;) {
      HapDecodeWorkFunction work = nullptr;
      void *context = nullptr;
      unsigned int index = 0;
      {
        std::lock_guard lock(_mutex);
        if (!_work || _next >= _count)
          return;
        work = _work;
        context = _context;
        index = _next++;
      }

      work(context, index);

      std::lock_guard lock(_mutex);
      if (++_done == _count)
        _finished.notify_all();
    }
  }

  void stop() {
    for (auto &thread : _threads)
      thread.request_stop();
    // A worker parked on the condition variable wakes through its stop token,
    // but only if it is actually waiting when the request lands.
    _wake.notify_all();
    _threads.clear();
  }

  std::mutex _mutex;
  std::condition_variable_any _wake;
  std::condition_variable_any _finished;
  std::vector<std::jthread> _threads;

  HapDecodeWorkFunction _work = nullptr;
  void *_context = nullptr;
  unsigned int _count = 0;
  unsigned int _next = 0;
  unsigned int _done = 0;
  uint64_t _generation = 0;
};

void chunkCallback(HapDecodeWorkFunction work, void *context,
                   unsigned int count, void *info) {
  static_cast<ChunkWorkers *>(info)->run(work, context, count);
}

// ---------------------------------------------------------------------------
// Frame buffers
// ---------------------------------------------------------------------------

// A decoded frame stays alive as long as its consumer holds it, so each decode
// takes a buffer and the frame gives it back when it goes. Reused rather than
// freed: every frame is the same size, and there is rarely more than one in
// flight.
//
// Shared rather than owned by the session, because a frame may outlive the
// session that produced it -- closing a decoder must not strand a frame that is
// still being uploaded.
class BufferPool : public std::enable_shared_from_this<BufferPool> {
public:
  std::shared_ptr<std::vector<unsigned char>> take(size_t size) {
    std::vector<unsigned char> buffer;
    {
      std::lock_guard lock(_mutex);
      if (!_free.empty()) {
        buffer = std::move(_free.back());
        _free.pop_back();
      }
    }
    buffer.resize(size);
    return {new std::vector<unsigned char>(std::move(buffer)),
            [pool = shared_from_this()](std::vector<unsigned char> *used) {
              pool->give(std::move(*used));
              delete used;
            }};
  }

private:
  void give(std::vector<unsigned char> &&buffer) {
    std::lock_guard lock(_mutex);
    if (_free.size() < 4)
      _free.push_back(std::move(buffer));
  }

  std::mutex _mutex;
  std::vector<std::vector<unsigned char>> _free;
};

// ---------------------------------------------------------------------------
// Decoding
// ---------------------------------------------------------------------------

// What the whole frame is, given what its textures are. The spec permits one
// combination of two: scaled YCoCg plus a BC4 alpha (Hap Q Alpha).
PhPixelFormat phHapFrameFormat(const PhPixelFormat *planeFormats,
                               unsigned int count) {
  if (count == 1)
    return planeFormats[0];
  if (count == 2 && planeFormats[0] == PhPixelFormat::BC3_YCoCg &&
      planeFormats[1] == PhPixelFormat::BC4_R)
    return PhPixelFormat::BC3_YCoCg_BC4_A;
  return PhPixelFormat::Unknown;
}

bool callerAcceptsBlocks(const PhVideoDecodeOptions &options) {
  if (options.acceptCompressedVideo)
    return true;
  // A caller that named a compressed format has said the same thing the long
  // way round.
  switch (options.preferredFormat) {
  case PhPixelFormat::BC1_RGB:
  case PhPixelFormat::BC3_RGBA:
  case PhPixelFormat::BC3_YCoCg:
  case PhPixelFormat::BC3_YCoCg_BC4_A:
  case PhPixelFormat::BC4_R:
    return true;
  default:
    return false;
  }
}

bool nameIsHap(const char *codecName) {
  return codecName &&
         (strcmp(codecName, "hap") == 0 || strcmp(codecName, "Hap") == 0);
}

class HapSession : public PhVideoDecodeSession {
public:
  HapSession(int width, int height) : _width(width), _height(height) {}

  bool decode(const PhEncodedVideoPacket &packet,
              PhVideoFrame &frame) override {
    if (!packet.data || packet.size <= 0)
      return false;

    const unsigned long packetBytes = static_cast<unsigned long>(packet.size);

    unsigned int textureCount = 0;
    if (HapGetFrameTextureCount(packet.data, packetBytes, &textureCount) !=
        HapResult_No_Error)
      return false;
    if (textureCount < 1 || textureCount > 2) {
      PH_LOG_WARN("PhantomHap: {} textures per frame is not supported",
                  textureCount);
      return false;
    }

    // Per-texture formats first: the pair decides both the frame's format and
    // how much room the planes need, and a frame that names something we cannot
    // decode should cost nothing.
    PhPixelFormat planeFormats[2] = {PhPixelFormat::Unknown,
                                     PhPixelFormat::Unknown};
    for (unsigned int i = 0; i < textureCount; ++i) {
      unsigned int textureFormat = 0;
      if (HapGetFrameTextureFormat(packet.data, packetBytes, i,
                                   &textureFormat) != HapResult_No_Error)
        return false;
      planeFormats[i] = phHapTextureFormatToPixelFormat(textureFormat);
      if (planeFormats[i] == PhPixelFormat::Unknown) {
        PH_LOG_WARN("PhantomHap: unsupported HAP texture format 0x{:x}",
                    textureFormat);
        return false;
      }
    }

    const PhPixelFormat format = phHapFrameFormat(planeFormats, textureCount);
    if (format == PhPixelFormat::Unknown) {
      PH_LOG_WARN("PhantomHap: unsupported texture combination in a "
                  "{}-texture frame",
                  textureCount);
      return false;
    }

    // Planes go back to back in one buffer, which is how the frame hands
    // several of them to a single consumer.
    size_t planeOffsets[2] = {0, 0};
    size_t frameBytes = 0;
    for (unsigned int i = 0; i < textureCount; ++i) {
      planeOffsets[i] = frameBytes;
      frameBytes += phImageByteSize(_width, _height, planeFormats[i]);
    }

    // Released back to the pool by the frame, or here if this returns early.
    std::shared_ptr<std::vector<unsigned char>> buffer =
        _pool->take(frameBytes);

    size_t decodedBytes = 0;
    for (unsigned int i = 0; i < textureCount; ++i) {
      const size_t planeBytes =
          phImageByteSize(_width, _height, planeFormats[i]);
      unsigned long used = 0;
      unsigned int decodedFormat = 0;
      const unsigned int result = HapDecode(
          packet.data, packetBytes, i, chunkCallback, &_workers,
          buffer->data() + planeOffsets[i],
          static_cast<unsigned long>(planeBytes), &used, &decodedFormat);

      if (result != HapResult_No_Error || used == 0) {
        // Buffer_Too_Small means the frame's block count disagrees with the
        // dimensions the container reported, which is worth naming: everything
        // else here derives from those two numbers.
        PH_LOG_WARN("PhantomHap: decode failed (HapResult {}) on texture {} "
                    "for {}x{}, {} bytes",
                    result, i, _width, _height, planeBytes);
        return false;
      }
      decodedBytes += used;
    }

    frame = PhVideoFrame{};
    frame.width = _width;
    frame.height = _height;
    frame.format = format;
    frame.ptsSec = packet.ptsSec;
    frame.planeCount = static_cast<int>(textureCount);
    for (unsigned int i = 0; i < textureCount; ++i) {
      frame.planeData[i] = buffer->data() + planeOffsets[i];
      frame.planeStride[i] =
          static_cast<int>(phImageRowBytes(_width, planeFormats[i]));
      frame.planeOffset[i] = static_cast<int>(planeOffsets[i]);
    }
    frame.dataSize = static_cast<int>(decodedBytes);
    frame.storage = std::move(buffer);
    return true;
  }

  // Every HAP frame is a keyframe, so there is nothing buffered to discard.

private:
  int _width = 0;
  int _height = 0;
  ChunkWorkers _workers;
  std::shared_ptr<BufferPool> _pool = std::make_shared<BufferPool>();
};

} // namespace

bool PhHapCodec::canDecode(const PhVideoStreamInfo &stream,
                           const PhVideoDecodeOptions &options) const {
  if (!callerAcceptsBlocks(options))
    return false;

  // A tag settles it either way: the variants this plugin cannot decode are
  // HAP too, and claiming them would break playback that would otherwise fall
  // through to whatever the backend has.
  if (stream.codecTag != 0)
    return phHapIsSupportedTag(stream.codecTag);

  return nameIsHap(stream.codecName);
}

std::unique_ptr<PhVideoDecodeSession>
PhHapCodec::open(const PhVideoStreamInfo &stream,
                 const PhVideoDecodeOptions &) const {
  if (stream.width <= 0 || stream.height <= 0)
    return nullptr;
  return std::make_unique<HapSession>(stream.width, stream.height);
}

PH_REGISTRATION {
  PhType<PhHapCodec>("HapCodec")
      .module("Hap")
      .constructor<>()
      .base_class<PhVideoCodecInterface>();
}
