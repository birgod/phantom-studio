#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <rtc/rtc.hpp>

// Answering an offer, shared by the sending (WHEP) and receiving (WHIP) sides.

struct PhWebRtcIceSettings {
  // "stun:host:port" / "turn:user:pass@host:port"; none needed on a LAN.
  std::vector<std::string> iceServers;
};

// The payload type of `format` ("H264", "opus") the remote offers, or -1. For
// H.264 only packetization-mode=1 counts, and Constrained Baseline
// (profile-level-id 42e0xx) is preferred -- it is what the encoder produces.
int phWebRtcFindPayloadType(const rtc::Description::Media &media,
                            const std::string &format);

// The remote's m-line answered with exactly one codec: every other payload
// type is dropped. Direction is the reciprocal of the offer's.
rtc::Description::Media phWebRtcAccept(const rtc::Description::Media &remote,
                                       int payloadType);
// The remote's m-line declined (port 0 in the answer).
rtc::Description::Media phWebRtcDecline(const rtc::Description::Media &remote);

// Called with the parsed offer before it is applied: add one track per m-line
// (phWebRtcAccept or phWebRtcDecline) -- a track added before the remote
// description is what the answer carries for that mid.
using PhWebRtcAddTracks =
    std::function<bool(rtc::PeerConnection &pc, const rtc::Description &offer,
                       std::string &error)>;

// A connection answering `offerSdp`, its answer complete with candidates (it
// waits up to five seconds for gathering). Null with `error`.
std::shared_ptr<rtc::PeerConnection>
phWebRtcAnswer(const std::string &offerSdp, const PhWebRtcIceSettings &ice,
               const PhWebRtcAddTracks &addTracks, std::string &answerSdp,
               std::string &error);

// A random id for a session resource.
std::string phWebRtcSessionId();

// libdatachannel's log into the engine's; once per process.
void phWebRtcInitLogging();
