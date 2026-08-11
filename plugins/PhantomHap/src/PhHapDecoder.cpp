#include "PhHapDecoder.hpp"
#include "PhHapFormat.hpp"
#include <PhLog.hpp>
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

// ---------------------------------------------------------------------------
// Decoder context
// ---------------------------------------------------------------------------

struct HapContext {
  int width = 0;
  int height = 0;
  ChunkWorkers workers;

  // Frames stay alive until releaseFrame(), so each decode takes a buffer and
  // hands it back afterwards. Reused rather than freed: every frame is the
  // same size, and there is rarely more than one in flight.
  std::mutex bufferMutex;
  std::vector<std::vector<unsigned char>> freeBuffers;

  std::vector<unsigned char> takeBuffer(size_t size) {
    std::lock_guard lock(bufferMutex);
    if (!freeBuffers.empty()) {
      std::vector<unsigned char> buffer = std::move(freeBuffers.back());
      freeBuffers.pop_back();
      buffer.resize(size);
      return buffer;
    }
    return std::vector<unsigned char>(size);
  }

  void giveBuffer(std::vector<unsigned char> &&buffer) {
    std::lock_guard lock(bufferMutex);
    if (freeBuffers.size() < 4)
      freeBuffers.push_back(std::move(buffer));
  }
};

// A decoded frame's backing store, handed to PhEngine as owner and
// destroyed when it releases the frame.
struct HapFrameLease {
  std::vector<unsigned char> buffer;
};

void chunkCallback(HapDecodeWorkFunction work, void *context,
                   unsigned int count, void *info) {
  static_cast<HapContext *>(info)->workers.run(work, context, count);
}

size_t blockBytesFor(PhPixelFormat format) {
  return (format == PhPixelFormat::BC1_RGB ||
          format == PhPixelFormat::BC4_R)
             ? 8
             : 16;
}

// Bytes one row of 4x4 blocks occupies, which is what the frame stride means
// means for a compressed format.
size_t rowBytesFor(PhPixelFormat format, int width) {
  return static_cast<size_t>((width + 3) / 4) * blockBytesFor(format);
}

size_t frameBytesFor(PhPixelFormat format, int width, int height) {
  return rowBytesFor(format, width) * static_cast<size_t>((height + 3) / 4);
}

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

bool callerAcceptsBlocks(const PhVideoDecoderOptions *options) {
  if (!options)
    return false;
  if (options->acceptCompressedVideo)
    return true;
  // A caller that named a compressed format has said the same thing the long
  // way round.
  switch (options->preferredFormat) {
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

// ---------------------------------------------------------------------------
// PhVideoDecoderCodec
// ---------------------------------------------------------------------------

int hapCanDecode(const PhVideoStreamInfo *stream,
                 const PhVideoDecoderOptions *options) {
  if (!stream || !callerAcceptsBlocks(options))
    return 0;

  // A tag settles it either way: the variants this plugin cannot decode are
  // HAP too, and claiming them would break playback that would otherwise fall
  // through to whatever the backend has.
  if (stream->codecTag != 0)
    return phHapIsSupportedTag(stream->codecTag) ? 1 : 0;

  return nameIsHap(stream->codecName) ? 1 : 0;
}

PhVideoDecoderResult hapOpen(void **outContext,
                             const PhVideoStreamInfo *stream,
                             const PhVideoDecoderOptions *options) {
  (void)options;
  if (!outContext || !stream || stream->width <= 0 || stream->height <= 0)
    return PhVideoDecoderResult::InvalidArgument;

  auto *context = new HapContext();
  context->width = stream->width;
  context->height = stream->height;
  *outContext = context;
  return PhVideoDecoderResult::Success;
}

PhVideoDecoderResult hapDecodePacket(void *rawContext,
                                     const PhEncodedVideoPacket *packet,
                                     PhDecodedVideoFrame *outFrame) {
  auto *context = static_cast<HapContext *>(rawContext);
  if (!context || !packet || !packet->data || packet->size <= 0 || !outFrame)
    return PhVideoDecoderResult::InvalidArgument;

  const unsigned long packetBytes = static_cast<unsigned long>(packet->size);

  unsigned int textureCount = 0;
  if (HapGetFrameTextureCount(packet->data, packetBytes, &textureCount) !=
      HapResult_No_Error)
    return PhVideoDecoderResult::DecodeFailed;
  if (textureCount < 1 || textureCount > 2) {
    PH_LOG_WARN("PhantomHap: {} textures per frame is not supported",
                textureCount);
    return PhVideoDecoderResult::DecodeFailed;
  }

  // Per-texture formats first: the pair decides both the frame's format and
  // how much room the planes need, and a frame that names something we cannot
  // decode should cost nothing.
  PhPixelFormat planeFormats[2] = {PhPixelFormat::Unknown,
                                   PhPixelFormat::Unknown};
  for (unsigned int i = 0; i < textureCount; ++i) {
    unsigned int textureFormat = 0;
    if (HapGetFrameTextureFormat(packet->data, packetBytes, i,
                                 &textureFormat) != HapResult_No_Error)
      return PhVideoDecoderResult::DecodeFailed;
    planeFormats[i] = phHapTextureFormatToPixelFormat(textureFormat);
    if (planeFormats[i] == PhPixelFormat::Unknown) {
      PH_LOG_WARN("PhantomHap: unsupported HAP texture format 0x{:x}",
                  textureFormat);
      return PhVideoDecoderResult::DecodeFailed;
    }
  }

  const PhPixelFormat format = phHapFrameFormat(planeFormats, textureCount);
  if (format == PhPixelFormat::Unknown) {
    PH_LOG_WARN("PhantomHap: unsupported texture combination in a {}-texture "
                "frame",
                textureCount);
    return PhVideoDecoderResult::DecodeFailed;
  }

  // Planes go back to back in one buffer, which is how the frame hands several
  // of them to a single consumer.
  size_t planeOffsets[2] = {0, 0};
  size_t frameBytes = 0;
  for (unsigned int i = 0; i < textureCount; ++i) {
    planeOffsets[i] = frameBytes;
    frameBytes +=
        frameBytesFor(planeFormats[i], context->width, context->height);
  }

  auto *lease = new HapFrameLease{context->takeBuffer(frameBytes)};

  size_t decodedBytes = 0;
  for (unsigned int i = 0; i < textureCount; ++i) {
    const size_t planeBytes =
        frameBytesFor(planeFormats[i], context->width, context->height);
    unsigned long used = 0;
    unsigned int decodedFormat = 0;
    const unsigned int result = HapDecode(
        packet->data, packetBytes, i, chunkCallback, context,
        lease->buffer.data() + planeOffsets[i],
        static_cast<unsigned long>(planeBytes), &used, &decodedFormat);

    if (result != HapResult_No_Error || used == 0) {
      // Buffer_Too_Small means the frame's block count disagrees with the
      // dimensions the container reported, which is worth naming: everything
      // else here derives from those two numbers.
      PH_LOG_WARN("PhantomHap: decode failed (HapResult {}) on texture {} for "
                  "{}x{}, {} bytes",
                  result, i, context->width, context->height, planeBytes);
      context->giveBuffer(std::move(lease->buffer));
      delete lease;
      return PhVideoDecoderResult::DecodeFailed;
    }
    decodedBytes += used;
  }

  *outFrame = PhDecodedVideoFrame{};
  outFrame->width = context->width;
  outFrame->height = context->height;
  outFrame->format = format;
  outFrame->ptsSec = packet->ptsSec;
  outFrame->planeCount = static_cast<int>(textureCount);
  for (unsigned int i = 0; i < textureCount; ++i) {
    outFrame->planeData[i] = lease->buffer.data() + planeOffsets[i];
    outFrame->planeStride[i] =
        static_cast<int>(rowBytesFor(planeFormats[i], context->width));
    outFrame->planeOffset[i] = static_cast<int>(planeOffsets[i]);
  }
  outFrame->data = lease->buffer.data();
  outFrame->stride = outFrame->planeStride[0];
  outFrame->dataSize = static_cast<int>(decodedBytes);
  outFrame->owner = lease;
  return PhVideoDecoderResult::Success;
}

void hapReleaseFrame(void *rawContext, PhDecodedVideoFrame *frame) {
  if (!frame || !frame->owner)
    return;
  auto *lease = static_cast<HapFrameLease *>(frame->owner);
  if (auto *context = static_cast<HapContext *>(rawContext))
    context->giveBuffer(std::move(lease->buffer));
  delete lease;
  *frame = PhDecodedVideoFrame{};
}

// Every HAP frame is a keyframe, so there is nothing buffered to discard.
void hapFlush(void *) {}

void hapClose(void *rawContext) {
  delete static_cast<HapContext *>(rawContext);
}

const PhVideoDecoderCodec kCodec = {
    sizeof(PhVideoDecoderCodec),
    "PhantomHap",
    hapCanDecode,
    hapOpen,
    hapDecodePacket,
    hapReleaseFrame,
    hapFlush,
    hapClose,
};

} // namespace

const PhVideoDecoderCodec *phHapDecoderCodec() { return &kCodec; }
