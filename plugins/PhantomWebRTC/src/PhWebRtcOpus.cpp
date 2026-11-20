#include "PhWebRtcOpus.hpp"

#include <opus.h>

PhWebRtcOpusEncoder::~PhWebRtcOpusEncoder() { close(); }

bool PhWebRtcOpusEncoder::open(int channels, int bitrate) {
  close();
  if (channels < 1 || channels > 2)
    return false;
  int error = OPUS_OK;
  _encoder = opus_encoder_create(kSampleRate, channels, OPUS_APPLICATION_AUDIO,
                                 &error);
  if (error != OPUS_OK || !_encoder) {
    _encoder = nullptr;
    return false;
  }
  _channels = channels;
  opus_encoder_ctl(_encoder, OPUS_SET_BITRATE(bitrate > 0 ? bitrate : 128000));
  // Packets are lost on the way, not just late: in-band FEC lets the receiver
  // patch a missing one from the next.
  opus_encoder_ctl(_encoder, OPUS_SET_INBAND_FEC(1));
  opus_encoder_ctl(_encoder, OPUS_SET_PACKET_LOSS_PERC(5));
  _packet.resize(4000); // the largest a 20 ms Opus packet can be
  return true;
}

void PhWebRtcOpusEncoder::close() {
  if (_encoder)
    opus_encoder_destroy(_encoder);
  _encoder = nullptr;
  _pending.clear();
  _position = 0;
}

void PhWebRtcOpusEncoder::push(const float *interleaved, int frames,
                               const PacketFn &packet) {
  if (!_encoder || !interleaved || frames <= 0)
    return;
  _pending.insert(_pending.end(), interleaved,
                  interleaved + static_cast<size_t>(frames) * _channels);
  const size_t frameFloats = static_cast<size_t>(kFrameSamples) * _channels;
  size_t consumed = 0;
  while (_pending.size() - consumed >= frameFloats) {
    const int bytes = opus_encode_float(
        _encoder, _pending.data() + consumed, kFrameSamples, _packet.data(),
        static_cast<opus_int32>(_packet.size()));
    if (bytes > 0)
      packet(_packet.data(), static_cast<size_t>(bytes), _position);
    _position += kFrameSamples;
    consumed += frameFloats;
  }
  _pending.erase(_pending.begin(), _pending.begin() + consumed);
}

PhWebRtcOpusDecoder::~PhWebRtcOpusDecoder() { close(); }

bool PhWebRtcOpusDecoder::open(int channels) {
  close();
  if (channels < 1 || channels > 2)
    return false;
  int error = OPUS_OK;
  _decoder = opus_decoder_create(kSampleRate, channels, &error);
  if (error != OPUS_OK || !_decoder) {
    _decoder = nullptr;
    return false;
  }
  _channels = channels;
  return true;
}

void PhWebRtcOpusDecoder::close() {
  if (_decoder)
    opus_decoder_destroy(_decoder);
  _decoder = nullptr;
}

int PhWebRtcOpusDecoder::decode(const uint8_t *data, size_t size,
                                std::vector<float> &out) {
  if (!_decoder || !data || size == 0)
    return 0;
  // 120 ms is the longest packet Opus allows.
  constexpr int kMaxFrames = kSampleRate * 120 / 1000;
  out.resize(static_cast<size_t>(kMaxFrames) * _channels);
  const int frames =
      opus_decode_float(_decoder, data, static_cast<opus_int32>(size),
                        out.data(), kMaxFrames, 0);
  if (frames <= 0) {
    out.clear();
    return 0;
  }
  out.resize(static_cast<size_t>(frames) * _channels);
  return frames;
}
