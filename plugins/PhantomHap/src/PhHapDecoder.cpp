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

  // Frames stay alive until release_frame(), so each decode takes a buffer and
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

// A decoded frame's backing store, handed to avbridge as native_owner and
// destroyed when it releases the frame.
struct HapFrameLease {
  std::vector<unsigned char> buffer;
};

void chunkCallback(HapDecodeWorkFunction work, void *context,
                   unsigned int count, void *info) {
  static_cast<HapContext *>(info)->workers.run(work, context, count);
}

size_t blockBytesFor(avb_pixel_format format) {
  return (format == AVB_PIXEL_FORMAT_BC1_RGBA ||
          format == AVB_PIXEL_FORMAT_BC4_R)
             ? 8
             : 16;
}

// Bytes one row of 4x4 blocks occupies, which is what avb_video_frame::stride
// means for a compressed format.
size_t rowBytesFor(avb_pixel_format format, int width) {
  return static_cast<size_t>((width + 3) / 4) * blockBytesFor(format);
}

size_t frameBytesFor(avb_pixel_format format, int width, int height) {
  return rowBytesFor(format, width) * static_cast<size_t>((height + 3) / 4);
}

// What the whole frame is, given what its textures are. The spec permits one
// combination of two: scaled YCoCg plus a BC4 alpha (Hap Q Alpha).
avb_pixel_format phHapFrameFormat(const avb_pixel_format *planeFormats,
                                  unsigned int count) {
  if (count == 1)
    return planeFormats[0];
  if (count == 2 && planeFormats[0] == AVB_PIXEL_FORMAT_BC3_YCOCG &&
      planeFormats[1] == AVB_PIXEL_FORMAT_BC4_R)
    return AVB_PIXEL_FORMAT_BC3_YCOCG_BC4_A;
  return AVB_PIXEL_FORMAT_UNKNOWN;
}

bool callerAcceptsBlocks(const avb_decode_options *options) {
  if (!options)
    return false;
  if (options->accept_compressed_video)
    return true;
  // A caller that named a compressed format has said the same thing the long
  // way round.
  switch (options->video_format) {
  case AVB_PIXEL_FORMAT_BC1_RGBA:
  case AVB_PIXEL_FORMAT_BC3_RGBA:
  case AVB_PIXEL_FORMAT_BC3_YCOCG:
  case AVB_PIXEL_FORMAT_BC3_YCOCG_BC4_A:
  case AVB_PIXEL_FORMAT_BC4_R:
  case AVB_PIXEL_FORMAT_BC5_RG:
  case AVB_PIXEL_FORMAT_BC7_RGBA:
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
// avb_video_decoder_plugin
// ---------------------------------------------------------------------------

int hapCanDecode(const avb_video_stream_info *stream,
                 const avb_decode_options *options) {
  if (!stream || !callerAcceptsBlocks(options))
    return 0;

  // A tag settles it either way: the variants this plugin cannot decode are
  // HAP too, and claiming them would break playback that would otherwise fall
  // through to whatever the backend has.
  if (stream->codec_tag != 0)
    return phHapIsSupportedTag(stream->codec_tag) ? 1 : 0;

  return nameIsHap(stream->codec_name) ? 1 : 0;
}

avb_result hapOpen(void **outContext, const avb_video_stream_info *stream,
                   const avb_decode_options *options) {
  (void)options;
  if (!outContext || !stream || stream->width <= 0 || stream->height <= 0)
    return AVB_ERROR_INVALID_ARGUMENT;

  auto *context = new HapContext();
  context->width = stream->width;
  context->height = stream->height;
  *outContext = context;
  return AVB_OK;
}

avb_result hapDecodePacket(void *rawContext, const avb_encoded_packet *packet,
                           avb_video_frame *outFrame) {
  auto *context = static_cast<HapContext *>(rawContext);
  if (!context || !packet || !packet->data || packet->size <= 0 || !outFrame)
    return AVB_ERROR_INVALID_ARGUMENT;

  const unsigned long packetBytes = static_cast<unsigned long>(packet->size);

  unsigned int textureCount = 0;
  if (HapGetFrameTextureCount(packet->data, packetBytes, &textureCount) !=
      HapResult_No_Error)
    return AVB_ERROR_DECODE_FAILED;
  if (textureCount < 1 || textureCount > 2) {
    PH_LOG_WARN("PhantomHap: {} textures per frame is not supported",
                textureCount);
    return AVB_ERROR_DECODE_FAILED;
  }

  // Per-texture formats first: the pair decides both the frame's format and
  // how much room the planes need, and a frame that names something we cannot
  // decode should cost nothing.
  avb_pixel_format planeFormats[2] = {AVB_PIXEL_FORMAT_UNKNOWN,
                                      AVB_PIXEL_FORMAT_UNKNOWN};
  for (unsigned int i = 0; i < textureCount; ++i) {
    unsigned int textureFormat = 0;
    if (HapGetFrameTextureFormat(packet->data, packetBytes, i,
                                 &textureFormat) != HapResult_No_Error)
      return AVB_ERROR_DECODE_FAILED;
    planeFormats[i] = phHapTextureFormatToPixelFormat(textureFormat);
    if (planeFormats[i] == AVB_PIXEL_FORMAT_UNKNOWN) {
      PH_LOG_WARN("PhantomHap: unsupported HAP texture format 0x{:x}",
                  textureFormat);
      return AVB_ERROR_DECODE_FAILED;
    }
  }

  const avb_pixel_format format = phHapFrameFormat(planeFormats, textureCount);
  if (format == AVB_PIXEL_FORMAT_UNKNOWN) {
    PH_LOG_WARN("PhantomHap: unsupported texture combination in a {}-texture "
                "frame",
                textureCount);
    return AVB_ERROR_DECODE_FAILED;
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
      return AVB_ERROR_DECODE_FAILED;
    }
    decodedBytes += used;
  }

  *outFrame = avb_video_frame{};
  outFrame->width = context->width;
  outFrame->height = context->height;
  outFrame->format = format;
  outFrame->pts_sec = packet->pts_sec;
  outFrame->memory_type = AVB_VIDEO_MEMORY_CPU;
  outFrame->external_type = AVB_VIDEO_EXTERNAL_NONE;
  outFrame->plane_count = static_cast<int>(textureCount);
  for (unsigned int i = 0; i < textureCount; ++i) {
    outFrame->plane_data[i] = lease->buffer.data() + planeOffsets[i];
    outFrame->plane_stride[i] =
        static_cast<int>(rowBytesFor(planeFormats[i], context->width));
    outFrame->plane_offset[i] = static_cast<int>(planeOffsets[i]);
  }
  outFrame->data = lease->buffer.data();
  outFrame->stride = outFrame->plane_stride[0];
  outFrame->data_size = static_cast<int>(decodedBytes);
  outFrame->native_owner = lease;
  return AVB_OK;
}

void hapReleaseFrame(void *rawContext, avb_video_frame *frame) {
  if (!frame || !frame->native_owner)
    return;
  auto *lease = static_cast<HapFrameLease *>(frame->native_owner);
  if (auto *context = static_cast<HapContext *>(rawContext))
    context->giveBuffer(std::move(lease->buffer));
  delete lease;
  *frame = avb_video_frame{};
}

// Every HAP frame is a keyframe, so there is nothing buffered to discard.
void hapFlush(void *) {}

void hapClose(void *rawContext) {
  delete static_cast<HapContext *>(rawContext);
}

const avb_video_decoder_plugin kPlugin = {
    sizeof(avb_video_decoder_plugin),
    "PhantomHap",
    hapCanDecode,
    hapOpen,
    hapDecodePacket,
    hapReleaseFrame,
    hapFlush,
    hapClose,
};

} // namespace

const avb_video_decoder_plugin *phHapDecoderPlugin() { return &kPlugin; }
