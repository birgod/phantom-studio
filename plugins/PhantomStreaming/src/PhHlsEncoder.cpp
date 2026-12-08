#include "PhHlsEncoder.hpp"

#include "PhHlsStream.hpp"

PhCanvasEncoder::Settings
PhHlsEncoder::canvasSettings(const Settings &settings) {
  PhCanvasEncoder::Settings canvas;
  canvas.width = settings.width;
  canvas.height = settings.height;
  canvas.frameRate = settings.frameRate;
  canvas.bitrate = settings.bitrate;
  canvas.audioBitrate = settings.audioBitrate;
  // A keyframe at every segment boundary: segments can only start at one.
  canvas.keyframeInterval = settings.segmentDuration;
  canvas.lowLatency = settings.lowLatency;
  canvas.profile = PhMediaVideoProfile::H264High;
  // fMP4 keeps the parameter sets in the init segment's avcC.
  canvas.bitstream = PhMediaBitstream::LengthPrefixed;
  canvas.repeatParameterSets = false;
  return canvas;
}

void PhHlsSink::configure(const PhCanvasEncoder::Config &config) {
  PhHlsStream::Video video{config.width, config.height, config.avcC};
  PhHlsStream::Audio audio{config.sampleRate, config.channels,
                           config.audioSpecificConfig};
  _stream->configure(video, audio);
}

void PhHlsSink::video(const PhMediaPacket &packet) {
  _stream->addVideo(packet.data.data(), packet.data.size(), packet.pts,
                    packet.dts, packet.keyframe);
}

void PhHlsSink::audio(const PhMediaPacket &packet) {
  _stream->addAudio(packet.data.data(), packet.data.size(), packet.pts,
                    packet.duration);
}

void PhHlsSink::finish() { _stream->finish(); }
