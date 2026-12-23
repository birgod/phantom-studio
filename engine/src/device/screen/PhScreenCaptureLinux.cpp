#ifdef __linux__

#include "core/PhHostClock.hpp"
#include "core/PhImage.hpp"
#include "device/screen/PhPipeWire.hpp"
#include "device/screen/PhScreenCapture.hpp"
#include "device/screen/PhScreenPortal.hpp"
#include "video/PhVideoFramePool.hpp"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <format>
#include <utility>

#include <spa/buffer/meta.h>
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>
#include <spa/pod/builder.h>
#include <unistd.h>

namespace {

// Everything of PipeWire's happens within pump(), on the thread that calls it.
class PipeWireCapture final : public PhScreenCapture {
public:
  PipeWireCapture(std::shared_ptr<PhScreenPortal> grant,
                  PictureListener listener)
      : _pw(*PhPipeWire::get()), _grant(std::move(grant)),
        _listener(std::move(listener)) {}
  ~PipeWireCapture() override {
    if (_stream)
      _pw.pw_stream_destroy(_stream);
    if (_core)
      _pw.pw_core_disconnect(_core);
    if (_context)
      _pw.pw_context_destroy(_context);
    if (_loop)
      _pw.pw_main_loop_destroy(_loop);
  }

  bool start(std::string &why) {
    _loop = _pw.pw_main_loop_new(nullptr);
    if (_loop)
      _context =
          _pw.pw_context_new(_pw.pw_main_loop_get_loop(_loop), nullptr, 0);
    if (!_context) {
      why = "PipeWire does not start.";
      return false;
    }
    const int remote = _grant->openRemote(why);
    if (remote < 0)
      return false;
    // The connection closes it, also when there comes to be none.
    _core = _pw.pw_context_connect_fd(_context, remote, nullptr, 0);
    if (!_core) {
      why = std::format("PipeWire does not answer: {}.", std::strerror(errno));
      return false;
    }
    static const pw_core_events coreEvents = [] {
      pw_core_events events{};
      events.version = PW_VERSION_CORE_EVENTS;
      events.error = [](void *self, uint32_t id, int, int, const char *text) {
        if (id == PW_ID_CORE)
          static_cast<PipeWireCapture *>(self)->fail(text);
      };
      return events;
    }();
    pw_core_add_listener(_core, &_coreHook, &coreEvents, this);

    _stream = _pw.pw_stream_new(
        _core, "Screen Capture",
        _pw.pw_properties_new_string("media.type=Video media.category=Capture "
                                     "media.role=Screen"));
    if (!_stream) {
      why = "PipeWire gives no stream.";
      return false;
    }
    static const pw_stream_events streamEvents = [] {
      pw_stream_events events{};
      events.version = PW_VERSION_STREAM_EVENTS;
      events.state_changed = [](void *self, pw_stream_state before,
                                pw_stream_state now, const char *error) {
        static_cast<PipeWireCapture *>(self)->changed(before, now, error);
      };
      events.param_changed = [](void *self, uint32_t id, const spa_pod *param) {
        if (id == SPA_PARAM_Format)
          static_cast<PipeWireCapture *>(self)->agreed(param);
      };
      events.remove_buffer = [](void *self, pw_buffer *buffer) {
        auto *me = static_cast<PipeWireCapture *>(self);
        if (me->_held == buffer)
          me->_held = nullptr;
      };
      events.process = [](void *self) {
        static_cast<PipeWireCapture *>(self)->take();
      };
      return events;
    }();
    _pw.pw_stream_add_listener(_stream, &_streamHook, &streamEvents, this);

    uint8_t room[1024];
    spa_pod_builder builder;
    spa_pod_builder_init(&builder, room, sizeof(room));
    const spa_rectangle usual = SPA_RECTANGLE(1920, 1080),
                        least = SPA_RECTANGLE(1, 1),
                        most = SPA_RECTANGLE(16384, 16384);
    // 0 is as they come, which is only when something moved.
    const spa_fraction none = SPA_FRACTION(0, 1), usually = SPA_FRACTION(60, 1),
                       fastest = SPA_FRACTION(1000, 1);
    // No dmabuf: memory that is there to be read.
    const spa_pod *format = static_cast<spa_pod *>(spa_pod_builder_add_object(
        &builder, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format,
        SPA_POD_CHOICE_ENUM_Id(5, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRx,
                               SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_BGRA,
                               SPA_VIDEO_FORMAT_RGBA),
        SPA_FORMAT_VIDEO_size,
        SPA_POD_CHOICE_RANGE_Rectangle(&usual, &least, &most),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_Fraction(&none),
        SPA_FORMAT_VIDEO_maxFramerate,
        SPA_POD_CHOICE_RANGE_Fraction(&usually, &none, &fastest)));
    if (const int result = _pw.pw_stream_connect(
            _stream, PW_DIRECTION_INPUT, _grant->node(),
            static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT |
                                         PW_STREAM_FLAG_MAP_BUFFERS),
            &format, 1);
        result < 0) {
      why =
          std::format("PipeWire does not connect: {}.", std::strerror(-result));
      return false;
    }
    return true;
  }

  State pump(std::chrono::milliseconds budget) override {
    // One that is due is given out on time, and not when the next one comes.
    auto wait = budget;
    if (_fresh)
      wait =
          std::clamp(std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::nanoseconds(_due - PhHostClock::now())),
                     std::chrono::milliseconds(0), budget);
    pw_loop *loop = _pw.pw_main_loop_get_loop(_loop);
    pw_loop_enter(loop);
    const int result = pw_loop_iterate(loop, static_cast<int>(wait.count()));
    pw_loop_leave(loop);
    if (result < 0 && result != -EINTR)
      fail(std::strerror(-result));
    if (_grant->isClosed())
      return State::Ended;
    if (!_error.empty())
      return State::Failed;
    if (_gone)
      return State::Ended;
    if (_fresh && PhHostClock::now() >= _due)
      give();
    return State::Running;
  }

  std::string error() const override { return _error; }
  int width() const override { return _width; }
  int height() const override { return _height; }

  void setCrop(const PhScreenCrop &crop) override {
    if (_crop == crop)
      return;
    _crop = crop;
    _fresh = _held != nullptr;
  }
  void setMaxRate(double perSecond) override {
    _apart = perSecond > 0.0 ? static_cast<int64_t>(1e9 / perSecond) : 0;
    _due = _given + _apart;
  }

private:
  void fail(const char *why) {
    if (_error.empty())
      _error = std::format("PipeWire: {}.", why ? why : "it failed");
  }

  void changed(pw_stream_state before, pw_stream_state now, const char *error) {
    if (now == PW_STREAM_STATE_ERROR) {
      // What it showed has gone, for one that ran.
      if (before == PW_STREAM_STATE_STREAMING ||
          before == PW_STREAM_STATE_PAUSED)
        _gone = true;
      else
        fail(error);
    } else if (now == PW_STREAM_STATE_UNCONNECTED) {
      _gone = true;
    }
  }

  // Which of the formats it comes in; how it is handed over follows from that.
  void agreed(const spa_pod *param) {
    // Of the format before; its buffers go next.
    if (_held)
      _pw.pw_stream_queue_buffer(_stream, std::exchange(_held, nullptr));
    _fresh = false;
    spa_video_info_raw info{};
    if (!param || spa_format_video_raw_parse(param, &info) < 0)
      return;
    _blueFirst = info.format == SPA_VIDEO_FORMAT_BGRx ||
                 info.format == SPA_VIDEO_FORMAT_BGRA;
    _format = info.size;
    uint8_t room[1024];
    spa_pod_builder builder;
    spa_pod_builder_init(&builder, room, sizeof(room));
    const spa_pod *params[] = {
        // One is always held here, and another is on its way.
        static_cast<spa_pod *>(spa_pod_builder_add_object(
            &builder, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
            SPA_PARAM_BUFFERS_buffers, SPA_POD_CHOICE_RANGE_Int(4, 3, 16),
            SPA_PARAM_BUFFERS_dataType,
            SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemFd) |
                                     (1 << SPA_DATA_MemPtr)))),
        static_cast<spa_pod *>(spa_pod_builder_add_object(
            &builder, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
            SPA_PARAM_META_type, SPA_POD_Id(SPA_META_Header),
            SPA_PARAM_META_size,
            SPA_POD_Int(static_cast<int>(sizeof(spa_meta_header))))),
        static_cast<spa_pod *>(spa_pod_builder_add_object(
            &builder, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta,
            SPA_PARAM_META_type, SPA_POD_Id(SPA_META_VideoCrop),
            SPA_PARAM_META_size,
            SPA_POD_Int(static_cast<int>(sizeof(spa_meta_region)))))};
    _pw.pw_stream_update_params(_stream, params, 3);
  }

  // Keeps the newest that has a picture. It stays here until there is another:
  // a screen where nothing moves sends no more, and may be cropped anew.
  void take() {
    while (pw_buffer *buffer = _pw.pw_stream_dequeue_buffer(_stream)) {
      const spa_buffer &spa = *buffer->buffer;
      const auto *header =
          static_cast<const spa_meta_header *>(spa_buffer_find_meta_data(
              &spa, SPA_META_Header, sizeof(spa_meta_header)));
      const bool picture =
          spa.n_datas > 0 && spa.datas[0].data &&
          spa.datas[0].chunk->size > 0 &&
          !(spa.datas[0].chunk->flags & SPA_CHUNK_FLAG_CORRUPTED) &&
          !(header && (header->flags & SPA_META_HEADER_FLAG_CORRUPTED));
      if (!picture) {
        _pw.pw_stream_queue_buffer(_stream, buffer);
        continue;
      }
      if (_held)
        _pw.pw_stream_queue_buffer(_stream, _held);
      _held = buffer;
      _heldTime = header ? header->pts : 0;
      _fresh = true;
    }
  }

  void give() {
    _fresh = false;
    if (!_held)
      return;
    const spa_data &data = _held->buffer->datas[0];
    // Of a window the buffer may have more than the window.
    spa_region part{{0, 0}, _format};
    if (const auto *region =
            static_cast<const spa_meta_region *>(spa_buffer_find_meta_data(
                _held->buffer, SPA_META_VideoCrop, sizeof(spa_meta_region)));
        region && spa_meta_region_is_valid(region))
      part = region->region;
    const int stride = data.chunk->stride > 0
                           ? data.chunk->stride
                           : static_cast<int>(_format.width) * 4;
    if (part.position.x < 0 || part.position.y < 0 ||
        part.position.x + part.size.width > _format.width ||
        part.position.y + part.size.height > _format.height ||
        // It is as large as it says.
        data.chunk->offset +
                static_cast<uint64_t>(stride) * (_format.height - 1) +
                _format.width * 4ull >
            data.maxsize)
      return;
    PhScreenPixels pixels;
    pixels.data = static_cast<const uint8_t *>(data.data) + data.chunk->offset +
                  static_cast<size_t>(part.position.y) * stride +
                  static_cast<size_t>(part.position.x) * 4;
    pixels.width = static_cast<int>(part.size.width);
    pixels.height = static_cast<int>(part.size.height);
    pixels.stride = stride;
    pixels.blueFirst = _blueFirst;
    std::shared_ptr<PhImage> image = phScreenPicture(pixels, _crop, _pool);
    if (!image)
      return;
    _width = pixels.width;
    _height = pixels.height;
    _given = PhHostClock::now();
    _due = _given + _apart;
    _listener(std::move(image), _heldTime);
  }

  const PhPipeWire &_pw;
  std::shared_ptr<PhScreenPortal> _grant;
  PictureListener _listener;
  pw_main_loop *_loop = nullptr;
  pw_context *_context = nullptr;
  pw_core *_core = nullptr;
  pw_stream *_stream = nullptr;
  spa_hook _coreHook{}, _streamHook{};

  std::string _error;
  bool _gone = false;
  bool _blueFirst = true;
  spa_rectangle _format{};
  pw_buffer *_held = nullptr;
  int64_t _heldTime = 0;
  bool _fresh = false; // what is held has not been given out
  int64_t _given = 0, _due = 0, _apart = 0;
  PhScreenCrop _crop;
  PhVideoFramePool _pool;
  int _width = 0, _height = 0;
};

} // namespace

std::shared_ptr<PhScreenGrant>
PhScreenCapture::ask(const Request &request,
                     const std::function<bool()> &waiting, std::string &why) {
  if (!PhPipeWire::get()) {
    why = "This machine has no PipeWire (libpipewire-0.3), which screens are "
          "captured through.";
    return nullptr;
  }
  return PhScreenPortal::ask(request, waiting, why);
}

std::unique_ptr<PhScreenCapture>
PhScreenCapture::open(std::shared_ptr<PhScreenGrant> grant,
                      PictureListener listener, std::string &why) {
  auto portal = std::dynamic_pointer_cast<PhScreenPortal>(std::move(grant));
  if (!portal || !PhPipeWire::get()) {
    why = "Nothing was chosen to be captured.";
    return nullptr;
  }
  auto capture =
      std::make_unique<PipeWireCapture>(std::move(portal), std::move(listener));
  if (!capture->start(why))
    return nullptr;
  return capture;
}

#endif
