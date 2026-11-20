#include "PhWebRtcBroadcast.hpp"

#include "PhWebRtcOpus.hpp"

#include <audio/PhResample.hpp>
#include <core/PhLog.hpp>
#include <media/PhMediaStreamEncoder.hpp>

#include <algorithm>
#include <cmath>
#include <random>

namespace {

uint32_t randomSsrc() {
  static std::mutex mutex;
  static std::mt19937 random{std::random_device{}()};
  std::lock_guard lock(mutex);
  return random() | 1u;
}

const char *kCname = "phantom";
const char *kStreamId = "phantom";

} // namespace

struct PhWebRtcBroadcast::Viewer {
  std::string id;
  std::shared_ptr<rtc::PeerConnection> pc;
  std::shared_ptr<rtc::Track> video;
  std::shared_ptr<rtc::Track> audio;
  // A decoder can only start at an IDR, so a new viewer is sent nothing until
  // one goes out.
  std::atomic<bool> waitingForKeyframe{true};
  std::atomic<bool> gone{false};
  std::atomic<unsigned> remb{0};
};

struct PhWebRtcBroadcast::Media {
  PhMediaStreamEncoder video;
  bool videoOpen = false;
  bool videoFailed = false;
  int bitrate = 0;

  PhWebRtcOpusEncoder opus;
  int inputRate = 0;
  std::vector<PhStreamResampler> resamplers;
  std::vector<float> planar[2];
  std::vector<float> resampled[2];
  std::vector<float> stereo;
  // Audio is timed by counting samples from when it (re)started; a pause in
  // listening starts a new count, so timestamps never run behind the clock.
  double audioStart = 0.0;
  bool audioRunning = false;
};

PhWebRtcBroadcast::PhWebRtcBroadcast(Settings settings)
    : _settings(std::move(settings)), _start(std::chrono::steady_clock::now()),
      _frameRate(_settings.frameRate > 0 ? _settings.frameRate : 30.0),
      _media(std::make_unique<Media>()) {}

PhWebRtcBroadcast::~PhWebRtcBroadcast() { close(); }

double PhWebRtcBroadcast::clock() const {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - _start)
      .count();
}

bool PhWebRtcBroadcast::answer(const std::string &offer, std::string &answerSdp,
                               std::string &sessionId, std::string &error) {
  auto viewer = std::make_shared<Viewer>();
  viewer->id = phWebRtcSessionId();
  std::weak_ptr<PhWebRtcBroadcast> self = weak_from_this();
  std::weak_ptr<Viewer> weakViewer = viewer;

  auto addTracks = [&](rtc::PeerConnection &pc, const rtc::Description &remote,
                       std::string &failure) {
    for (int i = 0; i < remote.mediaCount(); ++i) {
      auto entry = remote.media(i);
      auto *media = std::get_if<const rtc::Description::Media *>(&entry);
      if (!media)
        continue; // a data channel: libdatachannel answers it itself
      const rtc::Description::Media &m = **media;
      const bool isVideo = m.type() == "video";
      const bool isAudio = m.type() == "audio";
      const int pt = isVideo ? phWebRtcFindPayloadType(m, "H264")
                   : isAudio ? phWebRtcFindPayloadType(m, "opus")
                             : -1;
      const bool taken = (isVideo && viewer->video) || (isAudio && viewer->audio);
      if (pt < 0 || taken) {
        auto declined = pc.addTrack(phWebRtcDecline(m));
        (void)declined;
        continue;
      }
      const uint32_t ssrc = randomSsrc();
      rtc::Description::Media local = phWebRtcAccept(m, pt);
      local.addSSRC(ssrc, kCname, kStreamId, isVideo ? "video" : "audio");
      auto track = pc.addTrack(local);
      if (isVideo) {
        auto config = std::make_shared<rtc::RtpPacketizationConfig>(
            ssrc, kCname, static_cast<uint8_t>(pt), rtc::H264RtpPacketizer::ClockRate);
        auto chain = std::make_shared<rtc::H264RtpPacketizer>(
            rtc::NalUnit::Separator::StartSequence, config);
        chain->addToChain(std::make_shared<rtc::RtcpSrReporter>(config));
        chain->addToChain(std::make_shared<rtc::RtcpNackResponder>());
        chain->addToChain(std::make_shared<rtc::PliHandler>([self] {
          if (auto broadcast = self.lock())
            broadcast->_keyframeWanted = true;
        }));
        chain->addToChain(std::make_shared<rtc::RembHandler>([weakViewer](unsigned bitrate) {
          if (auto v = weakViewer.lock())
            v->remb = bitrate;
        }));
        track->setMediaHandler(chain);
        track->onOpen([self] {
          if (auto broadcast = self.lock())
            broadcast->_keyframeWanted = true;
        });
        viewer->video = track;
      } else {
        auto config = std::make_shared<rtc::RtpPacketizationConfig>(
            ssrc, kCname, static_cast<uint8_t>(pt), rtc::OpusRtpPacketizer::DefaultClockRate);
        auto chain = std::make_shared<rtc::OpusRtpPacketizer>(config);
        chain->addToChain(std::make_shared<rtc::RtcpSrReporter>(config));
        track->setMediaHandler(chain);
        viewer->audio = track;
      }
    }
    if (!viewer->video && !viewer->audio) {
      failure = "the offer has neither H.264 (packetization-mode=1) nor Opus";
      return false;
    }
    return true;
  };

  viewer->pc = phWebRtcAnswer(offer, _settings.ice, addTracks, answerSdp, error);
  if (!viewer->pc)
    return false;
  viewer->pc->onStateChange([weakViewer](rtc::PeerConnection::State state) {
    if (state == rtc::PeerConnection::State::Failed ||
        state == rtc::PeerConnection::State::Closed)
      if (auto v = weakViewer.lock())
        v->gone = true;
  });
  {
    std::lock_guard lock(_mutex);
    _viewers.push_back(viewer);
  }
  sessionId = viewer->id;
  PH_LOG_INFO("PhantomWebRTC: viewer {} joined ({} watching)", viewer->id,
              viewerCount());
  return true;
}

void PhWebRtcBroadcast::hangUp(const std::string &sessionId) {
  std::shared_ptr<Viewer> viewer;
  {
    std::lock_guard lock(_mutex);
    auto it = std::find_if(_viewers.begin(), _viewers.end(),
                           [&](const auto &v) { return v->id == sessionId; });
    if (it == _viewers.end())
      return;
    viewer = *it;
    _viewers.erase(it);
  }
  // Outside the lock: closing waits for the connection's threads, which may
  // be inside a callback that takes it.
  viewer->pc->close();
  PH_LOG_INFO("PhantomWebRTC: viewer {} left", sessionId);
}

int PhWebRtcBroadcast::viewerCount() const {
  std::lock_guard lock(_mutex);
  return static_cast<int>(_viewers.size());
}

void PhWebRtcBroadcast::close() {
  std::vector<std::shared_ptr<Viewer>> viewers;
  {
    std::lock_guard lock(_mutex);
    viewers.swap(_viewers);
  }
  for (auto &viewer : viewers)
    if (viewer->pc)
      viewer->pc->close();
}

void PhWebRtcBroadcast::reap() {
  std::vector<std::shared_ptr<Viewer>> gone;
  {
    std::lock_guard lock(_mutex);
    auto it = std::stable_partition(_viewers.begin(), _viewers.end(),
                                    [](const auto &v) { return !v->gone; });
    gone.assign(std::make_move_iterator(it), std::make_move_iterator(_viewers.end()));
    _viewers.erase(it, _viewers.end());
  }
  for (auto &viewer : gone) {
    viewer->pc->close();
    PH_LOG_INFO("PhantomWebRTC: viewer {} disconnected", viewer->id);
  }
}

std::vector<std::shared_ptr<PhWebRtcBroadcast::Viewer>>
PhWebRtcBroadcast::snapshot() const {
  std::lock_guard lock(_mutex);
  return _viewers;
}

bool PhWebRtcBroadcast::ensureVideoEncoder() {
  Media &m = *_media;
  if (m.videoOpen)
    return true;
  if (m.videoFailed)
    return false;
  PhMediaStreamEncoder::VideoConfig config;
  config.width = _settings.width;
  config.height = _settings.height;
  config.frameRate = _frameRate.load();
  config.inputFormat = PhPixelFormat::RGBA8;
  config.bitrate = _settings.bitrate;
  config.rateControl = PhMediaRateControl::CBR;
  config.profile = PhMediaVideoProfile::H264ConstrainedBaseline;
  config.gopSize = _settings.keyframeInterval > 0
                       ? _settings.keyframeInterval
                       : std::max(1, static_cast<int>(std::lround(config.frameRate * 2)));
  config.lowLatency = true;
  config.repeatParameterSets = true;
  config.bitstream = PhMediaBitstream::AnnexB;
  config.hardware = PhMediaHardware::Prefer;
  if (!m.video.openVideo(config)) {
    // Said once: a size the encoder refuses is refused for every frame.
    m.videoFailed = true;
    PH_LOG_ERROR("PhantomWebRTC: no H.264 encoder: {}", m.video.lastError());
    return false;
  }
  m.videoOpen = true;
  m.bitrate = _settings.bitrate;
  _hardware = m.video.info().hardware;
  return true;
}

void PhWebRtcBroadcast::updateBitrate(
    const std::vector<std::shared_ptr<Viewer>> &viewers) {
  unsigned lowest = 0;
  for (const auto &v : viewers) {
    const unsigned remb = v->remb.load();
    if (remb > 0 && (lowest == 0 || remb < lowest))
      lowest = remb;
  }
  const int target =
      lowest == 0 ? _settings.bitrate
                  : std::clamp(static_cast<int>(lowest), _settings.minBitrate,
                               _settings.bitrate);
  Media &m = *_media;
  // Only steps worth a reconfiguration: REMB moves every few hundred ms.
  if (std::abs(target - m.bitrate) * 10 < m.bitrate)
    return;
  if (m.video.setBitrate(target))
    m.bitrate = target;
}

void PhWebRtcBroadcast::sendVideo(const uint8_t *rgba, int stride) {
  reap();
  const auto viewers = snapshot();
  bool watching = false;
  for (const auto &v : viewers)
    watching = watching || (v->video && v->video->isOpen());
  if (!watching || !ensureVideoEncoder())
    return;
  Media &m = *_media;
  updateBitrate(viewers);
  if (_keyframeWanted.exchange(false))
    m.video.requestKeyframe();
  if (m.video.sendVideo(rgba, stride, clock()) == PhMediaStreamResult::Error) {
    PH_LOG_WARN("PhantomWebRTC: encoding failed: {}", m.video.lastError());
    return;
  }
  PhMediaPacket packet;
  while (m.video.receive(packet) == PhMediaStreamResult::Ok) {
    const rtc::FrameInfo info{std::chrono::duration<double>(packet.ptsSec())};
    for (const auto &v : viewers) {
      if (!v->video || !v->video->isOpen())
        continue;
      if (v->waitingForKeyframe) {
        if (!packet.keyframe) {
          _keyframeWanted = true;
          continue;
        }
        v->waitingForKeyframe = false;
      }
      try {
        v->video->sendFrame(reinterpret_cast<const std::byte *>(packet.data.data()),
                            packet.data.size(), info);
      } catch (const std::exception &e) {
        PH_LOG_DEBUG("PhantomWebRTC: video to {} failed: {}", v->id, e.what());
      }
    }
  }
}

void PhWebRtcBroadcast::sendAudio(const float *interleaved, int frames,
                                  int channels, int sampleRate) {
  if (!interleaved || frames <= 0 || channels <= 0 || sampleRate <= 0)
    return;
  const auto viewers = snapshot();
  bool listening = false;
  for (const auto &v : viewers)
    listening = listening || (v->audio && v->audio->isOpen());
  Media &m = *_media;
  if (!listening) {
    m.audioRunning = false;
    return;
  }
  if (!m.opus.isOpen() && !m.opus.open(2, _settings.audioBitrate)) {
    PH_LOG_ERROR("PhantomWebRTC: the Opus encoder did not open");
    return;
  }
  if (!m.audioRunning) {
    // A fresh count: the encoder's position restarts with it.
    m.opus.open(2, _settings.audioBitrate);
    m.audioStart = clock();
    m.audioRunning = true;
  }
  if (m.inputRate != sampleRate) {
    m.inputRate = sampleRate;
    m.resamplers.clear();
    if (sampleRate != PhWebRtcOpusEncoder::kSampleRate)
      for (int c = 0; c < 2; ++c)
        m.resamplers.emplace_back(sampleRate, PhWebRtcOpusEncoder::kSampleRate);
  }
  // Stereo: the first two channels, or the one channel twice.
  for (int c = 0; c < 2; ++c) {
    const int source = std::min(c, channels - 1);
    m.planar[c].resize(static_cast<size_t>(frames));
    for (int f = 0; f < frames; ++f)
      m.planar[c][f] = interleaved[static_cast<size_t>(f) * channels + source];
    m.resampled[c].clear();
    if (m.resamplers.empty())
      m.resampled[c] = m.planar[c];
    else
      m.resamplers[c].push(m.planar[c].data(), m.planar[c].size(), m.resampled[c]);
  }
  const size_t out = std::min(m.resampled[0].size(), m.resampled[1].size());
  m.stereo.resize(out * 2);
  for (size_t f = 0; f < out; ++f) {
    m.stereo[f * 2] = m.resampled[0][f];
    m.stereo[f * 2 + 1] = m.resampled[1][f];
  }
  const double start = m.audioStart;
  m.opus.push(m.stereo.data(), static_cast<int>(out),
              [&](const uint8_t *data, size_t size, int64_t sample) {
                const rtc::FrameInfo info{std::chrono::duration<double>(
                    start + double(sample) / PhWebRtcOpusEncoder::kSampleRate)};
                for (const auto &v : viewers) {
                  if (!v->audio || !v->audio->isOpen())
                    continue;
                  try {
                    v->audio->sendFrame(reinterpret_cast<const std::byte *>(data), size, info);
                  } catch (const std::exception &e) {
                    PH_LOG_DEBUG("PhantomWebRTC: audio to {} failed: {}", v->id, e.what());
                  }
                }
              });
}
