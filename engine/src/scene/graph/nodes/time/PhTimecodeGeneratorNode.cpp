#include "scene/graph/nodes/time/PhTimecodeGeneratorNode.hpp"

#include "PhEngine.hpp"
#include "audio/PhLtc.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhLog.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhTransport.hpp"
#include "network/PhArtNet.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhUdpSocket.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/PhSceneTransport.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <ctime>

namespace {

// Local time of day in seconds, to the microsecond.
double localSecondsOfDay() {
  const auto now = std::chrono::system_clock::now();
  const std::time_t whole = std::chrono::system_clock::to_time_t(now);
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &whole);
#else
  localtime_r(&whole, &local);
#endif
  const double fraction =
      std::chrono::duration<double>(
          now - std::chrono::system_clock::from_time_t(whole))
          .count();
  return local.tm_hour * 3600.0 + local.tm_min * 60.0 + local.tm_sec + fraction;
}

// A player's state as last read on its own thread, with when it was read.
struct Followed {
  std::atomic<bool> playing{false};
  std::atomic<double> position{0.0};
  std::atomic<double> rate{1.0};
  std::atomic<double> readAt{0.0}; // mix time
  std::atomic<bool> known{false};
  std::atomic<bool> asking{false};
};

} // namespace

struct PhTimecodeGeneratorNode::Impl {
  bool sendLtc = true;
  bool sendArtNet = false;
  std::string artNetHost = "255.255.255.255";
  int artNetStream = 0;
  PhUdpSocket socket;
  PhEndpoint artNetTarget;
  bool artNetReady = false;
  int64_t artNetSent = INT64_MIN;
  std::string bus;
  float level = -12.0f;
  PhTimecodeRate rate = PhTimecodeRate::Fps_30;
  PhTimecodeGeneratorSource source = PhTimecodeGeneratorSource::Internal;
  std::string start = "01:00:00:00";
  bool playOnStart = false;
  std::string target;
  std::string offset = "00:00:00:00";
  PhRef<PhSensorSourceResource> device;

  PhAudioServer *server = nullptr;
  std::unique_ptr<PhLtcSource> ltc;
  std::shared_ptr<Followed> followed = std::make_shared<Followed>();
  uint64_t seenPlay = 0, seenStop = 0, seenLocate = 0;
  bool following = false; // what the source was last told
  double followedSpeed = 0.0;

  PhTimecode label(int64_t frame) const {
    return PhTimecode::fromFrameNumber(frame, phTimecodeFrameRate(rate),
                                       phTimecodeDropFrame(rate));
  }
  double fps() const {
    return phFrameRateToRatio(phTimecodeFrameRate(rate), 0).toFps();
  }
  // A label as frames at the generator's rate; `fallback` when it is not one.
  double framesOf(const std::string &text, double fallback) const {
    const PhTimecode tc = PhTimecode::fromString(
        text, phTimecodeFrameRate(rate), phTimecodeDropFrame(rate));
    return tc.isValid() ? static_cast<double>(tc.toFrameNumber()) : fallback;
  }

  bool ensure() {
    auto *mixer = PhEngine::getInstance().findSubsystem<PhAudioServer>();
    if (!mixer || mixer->sampleRate() <= 0)
      return false;
    if (ltc && server == mixer)
      return true;
    release();
    server = mixer;
    ltc = std::make_unique<PhLtcSource>(mixer->sampleRate(), mixer);
    applySettings();
    heard = false;
    hear();
    following = false;
    return true;
  }
  // The source is the clock either way; in the mix only to be heard.
  bool heard = false;
  void hear() {
    if (!ltc || heard == sendLtc)
      return;
    if (sendLtc)
      server->addSource(ltc.get(), bus);
    else
      server->removeSource(ltc.get());
    heard = sendLtc;
  }
  void openArtNet() {
    artNetReady = false;
    socket.close();
    if (!sendArtNet)
      return;
    PhIpAddress ip;
    if (auto literal = PhIpAddress::fromString(artNetHost)) {
      ip = *literal;
    } else {
      const auto resolved = PhIpAddress::resolve(artNetHost);
      if (resolved.empty()) {
        PH_LOG_WARN("Timecode Generator: cannot find the host '{}'",
                    artNetHost);
        return;
      }
      ip = resolved.front();
    }
    artNetTarget = PhEndpoint(ip, kArtNetPort);
    artNetReady = socket.open(ip.family());
    if (artNetReady)
      socket.setBroadcast(true);
  }
  // A packet as each frame begins, while running.
  void sendFrame() {
    if (!artNetReady || !following)
      return;
    const int64_t frame = static_cast<int64_t>(std::floor(here() + 1e-6));
    if (frame == artNetSent)
      return;
    artNetSent = frame;
    const std::string packet = phArtNetTimecodePacket(
        label(frame), static_cast<uint8_t>(artNetStream));
    socket.sendTo(packet.data(), packet.size(), artNetTarget);
  }
  void applySettings() {
    if (!ltc)
      return;
    ltc->setRate(phTimecodeFrameRate(rate), phTimecodeDropFrame(rate));
    ltc->setLevel(std::pow(10.0f, level / 20.0f));
  }
  void release() {
    if (server && ltc && heard)
      server->removeSource(ltc.get());
    heard = false;
    ltc.reset();
    server = nullptr;
  }

  int64_t mixFrame() const {
    return std::llround(server->mixTime() * server->sampleRate());
  }
  double here() const { return ltc->positionAt(mixFrame()); }
  void tell(double position, double speed, bool running) {
    ltc->follow(mixFrame(), position, speed, running);
    following = running;
    followedSpeed = speed;
  }
  // Tell the source again only when it would otherwise be wrong.
  void keep(double position, double speed, bool running) {
    if (running == following && std::abs(speed - followedSpeed) < 1e-3 &&
        (!running || std::abs(here() - position) < 0.5))
      return;
    tell(position, speed, running);
  }

  // Where the followed player is now, in seconds; nullopt when unknown.
  std::optional<std::pair<double, double>> transportNow(PhGraphNode &node,
                                                        bool &playing) {
    if (target.empty())
      return std::nullopt;
    auto report = [&](PhTransport &transport) {
      followed->playing = transport.isPlaying();
      followed->position = transport.position();
      followed->rate = transport.rate();
      followed->readAt = server->mixTime();
      followed->known = true;
    };
    if (auto *graph = node.getGraph())
      if (auto *object = graph->findObjectById(target))
        if (PhTransport *transport = phFindTransport(object))
          report(*transport);
    auto *scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
    if (auto runtime =
            scenes ? scenes->findRuntimeForObject(target) : nullptr) {
      // Another scene's player is read on its thread: a frame late, with the
      // time it was read, so it is counted on to now.
      std::shared_ptr<Followed> f = followed;
      if (!f->asking.exchange(true)) {
        PhAudioServer *mixer = server;
        const std::string id = target;
        runtime->postTask([f, mixer, id](PhScene &scene) {
          if (PhTransport *t = phFindTransport(scene.findObjectById(id))) {
            f->playing = t->isPlaying();
            f->position = t->position();
            f->rate = t->rate();
            f->readAt = mixer->mixTime();
            f->known = true;
          }
          f->asking = false;
        });
      }
    } else if (PhTransport *transport =
                   phFindTransport(PhObjectRegistry::resolve(target))) {
      report(*transport); // a resource: any thread
    }
    if (!followed->known)
      return std::nullopt;
    playing = followed->playing;
    const double speed = playing ? followed->rate.load() : 0.0;
    const double seconds =
        followed->position + (server->mixTime() - followed->readAt) * speed;
    return std::pair{seconds, speed};
  }
};

PhTimecodeGeneratorNode::PhTimecodeGeneratorNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Timecode Generator");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("play");
  addExecInput("stop");
  addExecInput("locate");
  addInput("locateTo", "string");
  addOutput("timecode", "string");
  addOutput("running", "bool");
}

PhTimecodeGeneratorNode::~PhTimecodeGeneratorNode() { _impl->release(); }

bool PhTimecodeGeneratorNode::sendLtc() const { return _impl->sendLtc; }
void PhTimecodeGeneratorNode::setSendLtc(bool send) {
  if (_impl->sendLtc == send)
    return;
  _impl->sendLtc = send;
  _impl->hear();
  notifyPropertyChanged("sendLtc");
}

bool PhTimecodeGeneratorNode::sendArtNet() const { return _impl->sendArtNet; }
void PhTimecodeGeneratorNode::setSendArtNet(bool send) {
  if (_impl->sendArtNet == send)
    return;
  _impl->sendArtNet = send;
  if (_impl->ltc)
    _impl->openArtNet();
  notifyPropertyChanged("sendArtNet");
}

const std::string &PhTimecodeGeneratorNode::artNetHost() const {
  return _impl->artNetHost;
}
void PhTimecodeGeneratorNode::setArtNetHost(const std::string &host) {
  if (_impl->artNetHost == host)
    return;
  _impl->artNetHost = host;
  if (_impl->ltc)
    _impl->openArtNet();
  notifyPropertyChanged("artNetHost");
}

int PhTimecodeGeneratorNode::artNetStream() const {
  return _impl->artNetStream;
}
void PhTimecodeGeneratorNode::setArtNetStream(int stream) {
  stream = std::clamp(stream, 0, 255);
  if (_impl->artNetStream == stream)
    return;
  _impl->artNetStream = stream;
  notifyPropertyChanged("artNetStream");
}

const std::string &PhTimecodeGeneratorNode::bus() const { return _impl->bus; }
void PhTimecodeGeneratorNode::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  if (_impl->server && _impl->ltc && _impl->heard)
    _impl->server->addSource(_impl->ltc.get(), bus);
  notifyPropertyChanged("bus");
}

float PhTimecodeGeneratorNode::level() const { return _impl->level; }
void PhTimecodeGeneratorNode::setLevel(float dbfs) {
  dbfs = std::clamp(dbfs, -60.0f, 0.0f);
  if (_impl->level == dbfs)
    return;
  _impl->level = dbfs;
  _impl->applySettings();
  notifyPropertyChanged("level");
}

PhTimecodeRate PhTimecodeGeneratorNode::rate() const { return _impl->rate; }
void PhTimecodeGeneratorNode::setRate(PhTimecodeRate rate) {
  if (_impl->rate == rate)
    return;
  // The same moment in the new rate's frames.
  const bool moving = _impl->ltc && _impl->following;
  const double seconds =
      _impl->ltc ? _impl->here() / std::max(_impl->fps(), 1.0) : 0.0;
  _impl->rate = rate;
  _impl->applySettings();
  if (_impl->ltc)
    _impl->tell(seconds * _impl->fps(), moving ? _impl->followedSpeed : 0.0,
                moving);
  notifyPropertyChanged("rate");
}

PhTimecodeGeneratorSource PhTimecodeGeneratorNode::source() const {
  return _impl->source;
}
void PhTimecodeGeneratorNode::setSource(PhTimecodeGeneratorSource source) {
  if (_impl->source == source)
    return;
  _impl->source = source;
  notifyPropertyChanged("source");
}

const std::string &PhTimecodeGeneratorNode::start() const {
  return _impl->start;
}
void PhTimecodeGeneratorNode::setStart(const std::string &start) {
  if (_impl->start == start)
    return;
  _impl->start = start;
  notifyPropertyChanged("start");
}

bool PhTimecodeGeneratorNode::playOnStart() const { return _impl->playOnStart; }
void PhTimecodeGeneratorNode::setPlayOnStart(bool play) {
  if (_impl->playOnStart == play)
    return;
  _impl->playOnStart = play;
  notifyPropertyChanged("playOnStart");
}

const std::string &PhTimecodeGeneratorNode::target() const {
  return _impl->target;
}
void PhTimecodeGeneratorNode::setTarget(const std::string &id) {
  if (_impl->target == id)
    return;
  _impl->target = id;
  _impl->followed = std::make_shared<Followed>();
  notifyPropertyChanged("target");
}

const std::string &PhTimecodeGeneratorNode::offset() const {
  return _impl->offset;
}
void PhTimecodeGeneratorNode::setOffset(const std::string &offset) {
  if (_impl->offset == offset)
    return;
  _impl->offset = offset;
  notifyPropertyChanged("offset");
}

PhRef<PhSensorSourceResource> PhTimecodeGeneratorNode::device() const {
  return _impl->device.shared();
}
void PhTimecodeGeneratorNode::setDevice(PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
  notifyPropertyChanged("device");
}

void PhTimecodeGeneratorNode::onStart() {
  PhGraphNode::onStart();
  // What the pins held before the start is not news.
  if (auto *p = findInput("play"))
    _impl->seenPlay = p->revision();
  if (auto *p = findInput("stop"))
    _impl->seenStop = p->revision();
  if (auto *p = findInput("locate"))
    _impl->seenLocate = p->revision();
  if (!_impl->ensure())
    return;
  _impl->openArtNet();
  _impl->artNetSent = INT64_MIN;
  if (_impl->source == PhTimecodeGeneratorSource::Internal)
    _impl->tell(_impl->framesOf(_impl->start, 0.0), 1.0, _impl->playOnStart);
}

void PhTimecodeGeneratorNode::onStop() {
  if (_impl->ltc)
    _impl->tell(_impl->here(), 0.0, false);
  PhGraphNode::onStop();
}

void PhTimecodeGeneratorNode::onUnload() {
  _impl->release();
  _impl->socket.close();
  _impl->artNetReady = false;
  PhGraphNode::onUnload();
}

void PhTimecodeGeneratorNode::process() {
  auto &impl = *_impl;
  if (!impl.ensure())
    return;
  auto pulsed = [this](const char *name, uint64_t &seen) {
    const PhGraphPort *port = findInput(name);
    if (!port || port->revision() == seen)
      return false;
    seen = port->revision();
    return port->value().isValid();
  };
  const bool play = pulsed("play", impl.seenPlay);
  const bool stop = pulsed("stop", impl.seenStop);
  const bool locate = pulsed("locate", impl.seenLocate);
  const double fps = impl.fps();

  switch (impl.source) {
  case PhTimecodeGeneratorSource::Internal: {
    if (locate) {
      std::string to;
      if (auto *port = findInput("locateTo"); port && port->value().isString())
        to = port->value().toString();
      impl.tell(impl.framesOf(to.empty() ? impl.start : to, impl.here()), 1.0,
                impl.following);
    }
    if (stop)
      impl.tell(impl.here(), 0.0, false);
    if (play && !impl.following)
      impl.tell(impl.here(), 1.0, true);
    break;
  }
  case PhTimecodeGeneratorSource::TimeOfDay:
    impl.keep(localSecondsOfDay() * fps, 1.0, true);
    break;
  case PhTimecodeGeneratorSource::Transport: {
    bool playing = false;
    if (const auto now = impl.transportNow(*this, playing)) {
      const double offset = impl.framesOf(impl.offset, 0.0);
      impl.keep(offset + now->first * fps, now->second, playing);
    } else {
      impl.keep(impl.here(), 0.0, false);
    }
    break;
  }
  case PhTimecodeGeneratorSource::Timecode: {
    auto *device = impl.device.get();
    auto sensor = device ? device->find<PhTimecodeSensor>() : nullptr;
    const auto at =
        sensor ? phTimecodeAt(*sensor, PhFrameStamp::now()) : std::nullopt;
    if (at) {
      const double seconds =
          at->frames / std::max(at->frame.timecode.ratio().toFps(), 1.0);
      impl.keep(seconds * fps, at->frame.speed, at->frame.running);
    } else {
      impl.keep(impl.here(), 0.0, false);
    }
    break;
  }
  }

  impl.sendFrame();
  if (auto *port = findOutput("timecode"))
    port->setValue(PhVariant(
        impl.label(static_cast<int64_t>(std::floor(impl.here() + 1e-6)))
            .toString()));
  if (auto *port = findOutput("running"))
    port->setValue(PhVariant(impl.following));
}

PH_REGISTRATION {
  PhEnum<PhTimecodeGeneratorSource>("TimecodeGeneratorSource")
      .module("SceneGraph")
      .value("Internal", PhTimecodeGeneratorSource::Internal)
      .value("TimeOfDay", PhTimecodeGeneratorSource::TimeOfDay)
      .value("Transport", PhTimecodeGeneratorSource::Transport)
      .value("Timecode", PhTimecodeGeneratorSource::Timecode);

  PhType<PhTimecodeGeneratorNode>("TimecodeGeneratorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Time")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta(PhMeta::Description,
                 "Sends a timecode: LTC on an audio bus, Art-Net, or both.")
      .property("sendLtc", &PhTimecodeGeneratorNode::sendLtc,
                &PhTimecodeGeneratorNode::setSendLtc)
      .meta(PhMeta::Description, "Send linear timecode on an audio bus.")
      .property(
          "bus", [](const PhTimecodeGeneratorNode &n) { return n.bus(); },
          [](PhTimecodeGeneratorNode &n, const std::string &v) { n.setBus(v); })
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::EditorVisibleWhen, "sendLtc")
      .meta(PhMeta::Description,
            "The mix the code is sent on: route it to the output the other "
            "machines' LTC inputs are wired to. Empty is the master mix.")
      .property(
          "level", [](const PhTimecodeGeneratorNode &n) { return n.level(); },
          [](PhTimecodeGeneratorNode &n, float v) { n.setLevel(v); })
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 0.0)
      .meta(PhMeta::EditorVisibleWhen, "sendLtc")
      .meta(PhMeta::Description, "Peak level in dBFS.")
      .property("sendArtNet", &PhTimecodeGeneratorNode::sendArtNet,
                &PhTimecodeGeneratorNode::setSendArtNet)
      .meta(PhMeta::Description,
            "Send Art-Net timecode (OpTimeCode): what lighting consoles "
            "follow. Art-Net has 24, 25, 29.97 drop-frame and 30; 23.976 "
            "goes as 24 and 29.97 non-drop as 30.")
      .property(
          "artNetHost",
          [](const PhTimecodeGeneratorNode &n) { return n.artNetHost(); },
          [](PhTimecodeGeneratorNode &n, const std::string &v) {
            n.setArtNetHost(v);
          })
      .meta(PhMeta::EditorVisibleWhen, "sendArtNet")
      .meta(PhMeta::Description,
            "Where the packets go: a network's broadcast address (Art-Net's "
            "own is 2.255.255.255), or one console's address.")
      .property("artNetStream", &PhTimecodeGeneratorNode::artNetStream,
                &PhTimecodeGeneratorNode::setArtNetStream)
      .meta(PhMeta::EditorVisibleWhen, "sendArtNet")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 255)
      .meta(PhMeta::Description,
            "Which timecode this is, when there are several on one network.")
      .property("rate", &PhTimecodeGeneratorNode::rate,
                &PhTimecodeGeneratorNode::setRate)
      .meta(PhMeta::Description,
            "The code's rate. Whatever it follows is converted through "
            "seconds.")
      .property("source", &PhTimecodeGeneratorNode::source,
                &PhTimecodeGeneratorNode::setSource)
      .meta(PhMeta::Description,
            "Internal: its own clock, run by play / stop / locate. Time Of "
            "Day: this computer's clock. Transport: a player's position. "
            "Timecode: a timecode device's, sent on again.")
      .property(
          "start", [](const PhTimecodeGeneratorNode &n) { return n.start(); },
          [](PhTimecodeGeneratorNode &n, const std::string &v) {
            n.setStart(v);
          })
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals,
            static_cast<int>(PhTimecodeGeneratorSource::Internal))
      .meta(PhMeta::Description,
            "Where it is when the graph starts, and where locate goes when "
            "locateTo is empty.")
      .property("playOnStart", &PhTimecodeGeneratorNode::playOnStart,
                &PhTimecodeGeneratorNode::setPlayOnStart)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals,
            static_cast<int>(PhTimecodeGeneratorSource::Internal))
      .property(
          "target", [](const PhTimecodeGeneratorNode &n) { return n.target(); },
          [](PhTimecodeGeneratorNode &n, const std::string &v) {
            n.setTarget(v);
          })
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals,
            static_cast<int>(PhTimecodeGeneratorSource::Transport))
      .meta(PhMeta::Description,
            "The player to follow: a timeline, a media player, an audio "
            "player, in any open scene.")
      .property(
          "offset", [](const PhTimecodeGeneratorNode &n) { return n.offset(); },
          [](PhTimecodeGeneratorNode &n, const std::string &v) {
            n.setOffset(v);
          })
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals,
            static_cast<int>(PhTimecodeGeneratorSource::Transport))
      .meta(PhMeta::Description,
            "The timecode at the player's start (its position 0).")
      .property("device", &PhTimecodeGeneratorNode::device,
                &PhTimecodeGeneratorNode::setDevice)
      .meta(PhMeta::EditorVisibleWhen, "source")
      .meta(PhMeta::EditorVisibleEquals,
            static_cast<int>(PhTimecodeGeneratorSource::Timecode))
      .meta(PhMeta::Description,
            "The timecode device to follow: an LTC Reader, an Art-Net "
            "Timecode receiver.");
}
