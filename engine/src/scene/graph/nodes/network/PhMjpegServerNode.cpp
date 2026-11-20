#include "scene/graph/nodes/network/PhMjpegServerNode.hpp"

#include "core/PhByteArray.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "network/PhHttpServer.hpp"
#include "network/PhIpAddress.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace {

constexpr const char *kBoundary = "frame";
// How long a client waits for a picture before asking whether it is still
// wanted: what stopping the server waits for, at most.
constexpr auto kPoll = std::chrono::milliseconds(200);

} // namespace

struct PhMjpegServerNode::Impl {
  int port = 5000;
  std::string path = "/video_feed";
  int quality = 75;
  int maxWidth = 960;
  float maxRate = 10.0f;

  std::unique_ptr<PhHttpServer> server;
  std::string error;

  // The newest picture, encoded, for the clients' threads.
  std::mutex mutex;
  std::condition_variable fresh;
  std::shared_ptr<const std::string> jpeg;
  uint64_t sequence = 0;
  std::atomic<int> clients{0};

  // The graph thread's.
  const PhImage *lastPicture = nullptr;
  int64_t lastEncodeNs = 0;

  void serve(PhHttpServer::StreamWriter &write) {
    ++clients;
    uint64_t sent = 0;
    for (;;) {
      std::shared_ptr<const std::string> next;
      {
        std::unique_lock lock(mutex);
        fresh.wait_for(lock, kPoll, [&] { return sequence != sent; });
        if (sequence != sent) {
          next = jpeg;
          sent = sequence;
        }
      }
      if (!next) {
        if (!write(nullptr, 0))
          break;
        continue;
      }
      const std::string head = std::string("--") + kBoundary +
                               "\r\nContent-Type: image/jpeg\r\n"
                               "Content-Length: " +
                               std::to_string(next->size()) + "\r\n\r\n";
      if (!write(head.data(), head.size()) ||
          !write(next->data(), next->size()) || !write("\r\n", 2))
        break;
    }
    --clients;
  }
};

PhMjpegServerNode::PhMjpegServerNode() : _impl(std::make_unique<Impl>()) {
  setName("MJPEG Server");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("clients", "number");
  addOutput("error", "string");
}

PhMjpegServerNode::~PhMjpegServerNode() { onStop(); }

int PhMjpegServerNode::getPort() const { return _impl->port; }
void PhMjpegServerNode::setPort(int port) {
  port = std::clamp(port, 1, 65535);
  if (_impl->port == port)
    return;
  _impl->port = port;
  notifyPropertyChanged("port");
}
const std::string &PhMjpegServerNode::getPath() const { return _impl->path; }
void PhMjpegServerNode::setPath(const std::string &path) {
  const std::string p = path.empty() || path[0] != '/' ? "/" + path : path;
  if (_impl->path == p)
    return;
  _impl->path = p;
  notifyPropertyChanged("path");
}
int PhMjpegServerNode::getQuality() const { return _impl->quality; }
void PhMjpegServerNode::setQuality(int quality) {
  quality = std::clamp(quality, 1, 100);
  if (_impl->quality == quality)
    return;
  _impl->quality = quality;
  notifyPropertyChanged("quality");
}
int PhMjpegServerNode::getMaxWidth() const { return _impl->maxWidth; }
void PhMjpegServerNode::setMaxWidth(int pixels) {
  pixels = std::max(pixels, 0);
  if (_impl->maxWidth == pixels)
    return;
  _impl->maxWidth = pixels;
  notifyPropertyChanged("maxWidth");
}
float PhMjpegServerNode::getMaxRate() const { return _impl->maxRate; }
void PhMjpegServerNode::setMaxRate(float rate) {
  rate = std::max(rate, 0.0f);
  if (_impl->maxRate == rate)
    return;
  _impl->maxRate = rate;
  notifyPropertyChanged("maxRate");
}

int PhMjpegServerNode::clientCount() const { return _impl->clients; }

void PhMjpegServerNode::onStart() {
  onStop();
  _impl->error.clear();
  _impl->lastPicture = nullptr;
  _impl->lastEncodeNs = 0;
  _impl->server = std::make_unique<PhHttpServer>();
  _impl->server->stream(
      _impl->path,
      std::string("multipart/x-mixed-replace; boundary=") + kBoundary,
      [impl = _impl.get()](const PhHttpServer::Request &,
                           PhHttpServer::StreamWriter &write) {
        impl->serve(write);
      });
  if (!_impl->server->start(
          PhEndpoint(PhIpAddress::any(), static_cast<uint16_t>(_impl->port)))) {
    _impl->server.reset();
    _impl->error = "Port " + std::to_string(_impl->port) +
                   " cannot be served (another program has it?).";
  }
  findOutput("error")->setValue(_impl->error);
  findOutput("clients")->setValue(0.0);
}

void PhMjpegServerNode::onStop() {
  if (!_impl->server)
    return;
  _impl->fresh.notify_all();
  _impl->server->stop();
  _impl->server.reset();
}

void PhMjpegServerNode::process() {
  findOutput("clients")->setValue(static_cast<double>(_impl->clients.load()));
  findOutput("error")->setValue(_impl->error);
  const auto picture = findInput("image")->value().getAs<PhImage>();
  if (!picture || picture.get() == _impl->lastPicture || !_impl->server)
    return;
  _impl->lastPicture = picture.get();
  // No one watching: nothing to encode.
  if (_impl->clients == 0)
    return;
  const int64_t now = PhFrameStamp::now();
  if (_impl->maxRate > 0.0f && _impl->lastEncodeNs != 0 &&
      now - _impl->lastEncodeNs < static_cast<int64_t>(1e9 / _impl->maxRate))
    return;
  _impl->lastEncodeNs = now;

  std::shared_ptr<const PhImage> shown = picture;
  if (_impl->maxWidth > 0 && picture->width() > _impl->maxWidth) {
    const int h =
        std::max(1, picture->height() * _impl->maxWidth / picture->width());
    shown = PhImageOps::resize(*picture, _impl->maxWidth, h);
  }
  if (shown) {
    // ⚠️ RGB or grey only: JPEG has no alpha, and the encoder refuses RGBA
    // -- a picture with marks painted on it is RGBA.
    const PhPixelFormat f = shown->format();
    if (f != PhPixelFormat::RGB8 && f != PhPixelFormat::R8)
      shown = PhImageOps::convert(*shown, PhPixelFormat::RGB8);
  }
  PhByteArray bytes;
  if (!shown || !shown->encode("jpg", bytes, {{"quality", _impl->quality}}))
    return;
  auto encoded = std::make_shared<const std::string>(
      reinterpret_cast<const char *>(bytes.data()), bytes.size());
  {
    std::lock_guard lock(_impl->mutex);
    _impl->jpeg = std::move(encoded);
    ++_impl->sequence;
  }
  _impl->fresh.notify_all();
}

PH_REGISTRATION {
  PhType<PhMjpegServerNode>("MjpegServerNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("MJPEG Server"))
      .property("port", &PhMjpegServerNode::getPort,
                &PhMjpegServerNode::setPort)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 65535)
      .meta(PhMeta::Description,
            "The port served on every address of this computer. Taken when "
            "the graph starts.")
      .property("path", &PhMjpegServerNode::getPath,
                &PhMjpegServerNode::setPath)
      .meta(PhMeta::Description,
            "Where the video is: http://<this computer>:<port><path>. Taken "
            "when the graph starts.")
      .property("quality", &PhMjpegServerNode::getQuality,
                &PhMjpegServerNode::setQuality)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Description, "JPEG quality, 1 (smallest) to 100 (best).")
      .property("maxWidth", &PhMjpegServerNode::getMaxWidth,
                &PhMjpegServerNode::setMaxWidth)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "Pictures wider are shrunk to this, their aspect kept; 0 sends "
            "them as they are.")
      .property("maxRate", &PhMjpegServerNode::getMaxRate,
                &PhMjpegServerNode::setMaxRate)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Pictures a second at most; 0 sends every one.");
}
