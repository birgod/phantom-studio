#include "PhWebRtcPeer.hpp"

#include <core/PhLog.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <future>
#include <mutex>
#include <random>

namespace {

bool equalsIgnoreCase(const std::string &a, const std::string &b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) ==
                  std::tolower(static_cast<unsigned char>(y));
         });
}

std::string joined(const std::vector<std::string> &parts) {
  std::string out;
  for (const auto &part : parts)
    out += part + ";";
  return out;
}

} // namespace

int phWebRtcFindPayloadType(const rtc::Description::Media &media,
                            const std::string &format) {
  int best = -1;
  int bestScore = -1;
  for (int pt : media.payloadTypes()) {
    const auto *map = media.rtpMap(pt);
    if (!map || !equalsIgnoreCase(map->format, format))
      continue;
    int score = 0;
    if (equalsIgnoreCase(format, "H264")) {
      const std::string fmtp = joined(map->fmtps);
      if (fmtp.find("packetization-mode=1") == std::string::npos)
        continue;
      if (fmtp.find("profile-level-id=42e0") != std::string::npos)
        score = 2;
      else if (fmtp.find("profile-level-id=4200") != std::string::npos)
        score = 1;
    }
    if (score > bestScore) {
      best = pt;
      bestScore = score;
    }
  }
  return best;
}

rtc::Description::Media phWebRtcAccept(const rtc::Description::Media &remote,
                                       int payloadType) {
  rtc::Description::Media media = remote.reciprocate();
  for (int pt : media.payloadTypes())
    if (pt != payloadType)
      media.removeRtpMap(pt);
  return media;
}

rtc::Description::Media phWebRtcDecline(const rtc::Description::Media &remote) {
  rtc::Description::Media media = remote.reciprocate();
  media.markRemoved();
  return media;
}

std::shared_ptr<rtc::PeerConnection>
phWebRtcAnswer(const std::string &offerSdp, const PhWebRtcIceSettings &ice,
               const PhWebRtcAddTracks &addTracks, std::string &answerSdp,
               std::string &error) {
  try {
    rtc::Description offer(offerSdp, rtc::Description::Type::Offer);

    rtc::Configuration config;
    for (const auto &url : ice.iceServers)
      config.iceServers.emplace_back(url);
    // The answer is made by hand, once the tracks are what we want them to be.
    config.disableAutoNegotiation = true;
    auto pc = std::make_shared<rtc::PeerConnection>(config);

    auto gathered = std::make_shared<std::promise<void>>();
    auto done = gathered->get_future();
    auto once = std::make_shared<std::once_flag>();
    pc->onGatheringStateChange(
        [gathered, once](rtc::PeerConnection::GatheringState state) {
          if (state == rtc::PeerConnection::GatheringState::Complete)
            std::call_once(*once, [&] { gathered->set_value(); });
        });

    if (!addTracks(*pc, offer, error)) {
      pc->close();
      return nullptr;
    }
    pc->setRemoteDescription(offer);
    pc->setLocalDescription(rtc::Description::Type::Answer);
    if (done.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
      PH_LOG_WARN("PhantomWebRTC: ICE gathering is taking long; answering "
                  "with the candidates found so far");
    auto local = pc->localDescription();
    if (!local) {
      error = "no local description";
      pc->close();
      return nullptr;
    }
    answerSdp = std::string(*local);
    return pc;
  } catch (const std::exception &e) {
    error = e.what();
    return nullptr;
  }
}

std::string phWebRtcSessionId() {
  static std::mutex mutex;
  static std::mt19937_64 random{std::random_device{}()};
  std::lock_guard lock(mutex);
  static const char digits[] = "0123456789abcdef";
  std::string id;
  for (int i = 0; i < 16; ++i)
    id.push_back(digits[random() & 15]);
  return id;
}

void phWebRtcInitLogging() {
  static std::once_flag once;
  std::call_once(once, [] {
    rtc::InitLogger(rtc::LogLevel::Warning,
                    [](rtc::LogLevel level, std::string message) {
                      if (level <= rtc::LogLevel::Error)
                        PH_LOG_ERROR("libdatachannel: {}", message);
                      else
                        PH_LOG_WARN("libdatachannel: {}", message);
                    });
  });
}
