#include "PhWebRtcIngest.hpp"

#include <core/PhArrivalClock.hpp>
#include <core/PhHostClock.hpp>
#include <core/PhImage.hpp>
#include <core/PhLog.hpp>
#include <media/PhMediaStreamDecoder.hpp>
#include "PhWebRtcOpus.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <vector>

namespace {
// Sound kept for a consumer that stops reading: the publisher's clock is not
// ours, so without a ceiling it would grow forever.
constexpr int kAudioBacklogSeconds = 1;
// How often to ask for an IDR while there is no picture.
constexpr auto kKeyframeRetry = std::chrono::milliseconds(500);

int opusChannels(const rtc::Description::Media &media, int pt) {
  const auto *map = media.rtpMap(pt);
  return map && map->encParams == "2" ? 2 : 1;
}
} // namespace

struct PhWebRtcIngest::Session {
  std::string id;
  std::shared_ptr<rtc::PeerConnection> pc;
  std::shared_ptr<rtc::Track> video;
  std::shared_ptr<rtc::Track> audio;

  std::mutex
      videoMutex; // a track's frames may arrive on any of the pool's threads
  PhMediaStreamDecoder decoder;
  bool decoderOpen = false;
  uint64_t decoded = 0;
  std::chrono::steady_clock::time_point lastKeyRequest{};

  std::mutex audioMutex;
  PhWebRtcOpusDecoder opus;
  int opusChannels = 2;
  std::vector<float> pcm;

  std::atomic<bool> connected{false};
  std::atomic<bool> gone{false};

  void askForKeyframe() {
    const auto now = std::chrono::steady_clock::now();
    if (now - lastKeyRequest < kKeyframeRetry || !video)
      return;
    lastKeyRequest = now;
    try {
      video->requestKeyframe();
    } catch (const std::exception &) {
    }
  }
};

struct PhWebRtcIngest::Impl {
  std::string streamName;
  uint16_t port = 0;
  PhWebRtcIceSettings ice;
  std::shared_ptr<PhWebRtcServer> server;
  std::atomic<bool> acceptYuv{false};

  std::mutex sessionMutex;
  std::shared_ptr<Session> session;

  mutable std::mutex frameMutex;
  PhVideoFrame latest;
  PhArrivalClock arrivals;
  uint64_t frameCount = 0;

  std::mutex audioMutex;
  std::vector<float> audio; // interleaved at audioChannels
  int audioChannels = 0;

  void publishFrame(std::shared_ptr<PhImage> image, double ptsSec) {
    PhVideoFrame frame = phVideoFrameFromImage(std::move(image), ptsSec);
    if (!frame.isValid())
      return;
    std::lock_guard lock(frameMutex);
    frame.sequence = frameCount + 1;
    frame.captureTimeNs = arrivals.note(PhHostClock::now());
    latest = std::move(frame);
    ++frameCount;
  }

  void takeAudio(const std::vector<float> &pcm, int channels) {
    std::lock_guard lock(audioMutex);
    if (audioChannels != channels)
      audio.clear();
    audioChannels = channels;
    audio.insert(audio.end(), pcm.begin(), pcm.end());
    const size_t limit = static_cast<size_t>(kAudioBacklogSeconds) *
                         PhWebRtcOpusDecoder::kSampleRate * channels;
    if (audio.size() > limit)
      audio.erase(audio.begin(), audio.begin() + (audio.size() - limit));
  }

  void onVideo(Session &s, const rtc::binary &data,
               const rtc::FrameInfo &info) {
    std::lock_guard lock(s.videoMutex);
    if (!s.decoderOpen)
      return;
    const double pts =
        info.timestampSeconds ? info.timestampSeconds->count() : -1.0;
    const auto *bytes = reinterpret_cast<const uint8_t *>(data.data());
    if (s.decoder.send(bytes, data.size(), pts) == PhMediaStreamResult::Error) {
      // A frame with packets missing: start again at the next IDR.
      s.decoder.reset();
      s.askForKeyframe();
      return;
    }
    s.decoder.setRgba(!acceptYuv);
    for (;;) {
      std::shared_ptr<PhImage> image;
      double framePts = 0.0;
      const PhMediaStreamResult r = s.decoder.receiveVideo(image, &framePts);
      if (r == PhMediaStreamResult::Error) {
        s.decoder.reset();
        s.askForKeyframe();
        break;
      }
      if (r != PhMediaStreamResult::Ok)
        break;
      ++s.decoded;
      publishFrame(std::move(image), framePts);
    }
    if (s.decoded == 0)
      s.askForKeyframe();
  }

  void onAudio(Session &s, const rtc::binary &data) {
    std::lock_guard lock(s.audioMutex);
    const int frames = s.opus.decode(
        reinterpret_cast<const uint8_t *>(data.data()), data.size(), s.pcm);
    if (frames > 0)
      takeAudio(s.pcm, s.opus.channels());
  }
};

PhWebRtcIngest::PhWebRtcIngest(std::string streamName, uint16_t port,
                               PhWebRtcIceSettings ice)
    : _impl(std::make_unique<Impl>()) {
  _impl->streamName = streamName.empty() ? "phantom" : std::move(streamName);
  _impl->port = port;
  _impl->ice = std::move(ice);
}

PhWebRtcIngest::~PhWebRtcIngest() { close(); }

const std::string &PhWebRtcIngest::streamName() const {
  return _impl->streamName;
}

uint16_t PhWebRtcIngest::port() const {
  return _impl->server ? _impl->server->port() : _impl->port;
}

bool PhWebRtcIngest::open() {
  if (_impl->server)
    return true;
  std::string error;
  _impl->server = PhWebRtcServer::acquire(_impl->port, &error);
  if (!_impl->server) {
    PH_LOG_ERROR("PhantomWebRTC: cannot receive '{}': {}", _impl->streamName,
                 error);
    return false;
  }
  _impl->server->publish(PhWebRtcServer::Kind::Whip, _impl->streamName,
                         shared_from_this());
  PH_LOG_INFO(
      "PhantomWebRTC: publish to '{}' at http://localhost:{}{}",
      _impl->streamName, _impl->server->port(),
      PhWebRtcServer::path(PhWebRtcServer::Kind::Whip, _impl->streamName));
  return true;
}

void PhWebRtcIngest::close() {
  if (!_impl)
    return;
  if (_impl->server)
    _impl->server->unpublish(PhWebRtcServer::Kind::Whip, _impl->streamName,
                             this);
  std::shared_ptr<Session> session;
  {
    std::lock_guard lock(_impl->sessionMutex);
    session = std::move(_impl->session);
  }
  if (session && session->pc)
    session->pc->close();
  _impl->server.reset();
  std::lock_guard lock(_impl->frameMutex);
  _impl->latest = {};
}

bool PhWebRtcIngest::isOpen() const { return _impl->server != nullptr; }

bool PhWebRtcIngest::isReceiving() const {
  std::lock_guard lock(_impl->sessionMutex);
  return _impl->session && _impl->session->connected && !_impl->session->gone;
}

uint64_t PhWebRtcIngest::frameCount() const {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->frameCount;
}

PhVideoFrame PhWebRtcIngest::acquireFrame() {
  std::lock_guard lock(_impl->frameMutex);
  return _impl->latest;
}

void PhWebRtcIngest::setAcceptCompressedVideo(bool accept) {
  _impl->acceptYuv = accept;
}

int PhWebRtcIngest::audioSampleRate() const {
  return PhWebRtcOpusDecoder::kSampleRate;
}

int PhWebRtcIngest::readAudio(float *out, int frames, int channels) {
  if (!out || frames <= 0 || channels <= 0)
    return 0;
  std::lock_guard lock(_impl->audioMutex);
  const int have = _impl->audioChannels;
  if (have <= 0)
    return 0;
  const int available = static_cast<int>(_impl->audio.size()) / have;
  const int count = std::min(available, frames);
  for (int f = 0; f < count; ++f)
    for (int c = 0; c < channels; ++c)
      out[static_cast<size_t>(f) * channels + c] =
          _impl->audio[static_cast<size_t>(f) * have + std::min(c, have - 1)];
  _impl->audio.erase(_impl->audio.begin(),
                     _impl->audio.begin() + static_cast<size_t>(count) * have);
  return count;
}

bool PhWebRtcIngest::answer(const std::string &offer, std::string &answerSdp,
                            std::string &sessionId, std::string &error) {
  auto session = std::make_shared<Session>();
  session->id = phWebRtcSessionId();
  std::weak_ptr<Session> weakSession = session;
  std::weak_ptr<PhWebRtcIngest> self = weak_from_this();
  Impl *impl = _impl.get();

  auto addTracks = [&](rtc::PeerConnection &pc, const rtc::Description &remote,
                       std::string &failure) {
    for (int i = 0; i < remote.mediaCount(); ++i) {
      auto entry = remote.media(i);
      auto *media = std::get_if<const rtc::Description::Media *>(&entry);
      if (!media)
        continue;
      const rtc::Description::Media &m = **media;
      const bool isVideo = m.type() == "video";
      const bool isAudio = m.type() == "audio";
      const int pt = isVideo   ? phWebRtcFindPayloadType(m, "H264")
                     : isAudio ? phWebRtcFindPayloadType(m, "opus")
                               : -1;
      const bool taken =
          (isVideo && session->video) || (isAudio && session->audio);
      if (pt < 0 || taken) {
        auto declined = pc.addTrack(phWebRtcDecline(m));
        (void)declined;
        continue;
      }
      auto track = pc.addTrack(phWebRtcAccept(m, pt));
      // Received RTP goes through the RTCP session (receiver reports, PLI)
      // before the depacketizer reassembles it: a chain runs back to front.
      if (isVideo) {
        auto chain = std::make_shared<rtc::H264RtpDepacketizer>(
            rtc::NalUnit::Separator::LongStartSequence);
        chain->addToChain(std::make_shared<rtc::RtcpReceivingSession>());
        track->setMediaHandler(chain);
        track->onFrame(
            [self, weakSession, impl](rtc::binary data, rtc::FrameInfo info) {
              auto owner = self.lock();
              auto s = weakSession.lock();
              if (owner && s)
                impl->onVideo(*s, data, info);
            });
        session->video = track;
      } else {
        session->opusChannels = opusChannels(m, pt);
        auto chain = std::make_shared<rtc::OpusRtpDepacketizer>();
        chain->addToChain(std::make_shared<rtc::RtcpReceivingSession>());
        track->setMediaHandler(chain);
        track->onFrame(
            [self, weakSession, impl](rtc::binary data, rtc::FrameInfo) {
              auto owner = self.lock();
              auto s = weakSession.lock();
              if (owner && s)
                impl->onAudio(*s, data);
            });
        session->audio = track;
      }
    }
    if (!session->video && !session->audio) {
      failure = "the offer has neither H.264 (packetization-mode=1) nor Opus";
      return false;
    }
    return true;
  };

  // The decoder exists before any packet can arrive.
  PhMediaStreamDecoder::VideoConfig video;
  video.lowLatency = true; // WebRTC senders use no B-frames
  video.rgba = !impl->acceptYuv;
  video.hardware = PhMediaHardware::Prefer;
  session->decoderOpen = session->decoder.openVideo(video);
  if (!session->decoderOpen)
    PH_LOG_ERROR("PhantomWebRTC: no H.264 decoder: {}",
                 session->decoder.lastError());
  session->pc = phWebRtcAnswer(offer, impl->ice, addTracks, answerSdp, error);
  if (!session->pc)
    return false;
  session->opus.open(session->opusChannels);
  session->pc->onStateChange([weakSession](rtc::PeerConnection::State state) {
    auto s = weakSession.lock();
    if (!s)
      return;
    if (state == rtc::PeerConnection::State::Connected)
      s->connected = true;
    if (state == rtc::PeerConnection::State::Failed ||
        state == rtc::PeerConnection::State::Closed)
      s->gone = true;
  });

  std::shared_ptr<Session> previous;
  {
    std::lock_guard lock(impl->sessionMutex);
    previous = std::move(impl->session);
    impl->session = session;
  }
  if (previous && previous->pc) {
    previous->pc->close();
    PH_LOG_INFO("PhantomWebRTC: a new publisher replaced the one on '{}'",
                impl->streamName);
  }
  sessionId = session->id;
  PH_LOG_INFO("PhantomWebRTC: publisher {} on '{}'", session->id,
              impl->streamName);
  return true;
}

void PhWebRtcIngest::hangUp(const std::string &sessionId) {
  std::shared_ptr<Session> session;
  {
    std::lock_guard lock(_impl->sessionMutex);
    if (!_impl->session || _impl->session->id != sessionId)
      return;
    session = std::move(_impl->session);
  }
  if (session->pc)
    session->pc->close();
  PH_LOG_INFO("PhantomWebRTC: publisher {} left '{}'", sessionId,
              _impl->streamName);
}
