#pragma once

#include <core/PhColorSpace.hpp>
#include <media/PhMediaStream.hpp>

#include <cstdint>
#include <vector>

// CMAF (fragmented MP4) for HLS: an init segment (ftyp + moov) and fragments
// (moof + mdat), each track at its own timescale -- video at 90 kHz, audio at
// its sample rate -- so no timestamp is ever rounded.

struct PhCmafTrack {
  bool video = true;
  uint32_t timescale = 90000;
  int width = 0; // video
  int height = 0;
  // H.264 goes in an avc1 sample entry, HEVC in hvc1 (parameter sets only
  // in the hvcC, which is what Apple's players ask for).
  PhMediaVideoCodec codec = PhMediaVideoCodec::H264;
  // An HDR track states its colour (colr), mastering display (mdcv) and,
  // where known, light levels (clli) beside the decoder config; an SDR one
  // states nothing and is taken for BT.709.
  PhColorSpace color;
  PhHdrMetadata hdr;
  int sampleRate = 0; // audio
  int channels = 0;
  // How much of the track, from its zero, lies before the movie begins and is
  // decoded without being played: an encoder's priming. In the timescale.
  int64_t lead = 0;
  // avcC or hvcC for video, AudioSpecificConfig for AAC.
  std::vector<uint8_t> config;
};

struct PhCmafSample {
  std::vector<uint8_t> data; // H.264/HEVC: length-prefixed NAL units
  int64_t dts = 0;           // track timescale
  int32_t ctsOffset = 0;     // pts - dts
  uint32_t duration = 0;
  bool keyframe = false;
};

// Where one track's samples are in a finished file, for its index.
struct PhMp4SampleTable {
  struct Chunk { // samples that lie end to end
    uint64_t offset = 0;
    uint32_t samples = 0;
  };
  struct Sample {
    uint32_t size = 0;
    uint32_t duration = 0;
    int32_t ctsOffset = 0;
    bool keyframe = false;
  };
  int64_t start = 0; // the first sample's dts
  std::vector<Chunk> chunks;
  std::vector<Sample> samples;

  // Adds samples written one after another from `offset` on. A gap before one
  // lengthens the sample ahead of it: an index has no other way to say it.
  void add(const std::vector<PhCmafSample> &list, uint64_t offset);

private:
  int64_t _lastDts = 0;
};

class PhCmafMuxer {
public:
  explicit PhCmafMuxer(std::vector<PhCmafTrack> tracks);

  const std::vector<PhCmafTrack> &tracks() const { return _tracks; }

  std::vector<uint8_t> initSegment() const;

  // One fragment: samples per track (index as in tracks()), empty tracks
  // left out of the moof. `segmentStart` puts an styp box first, which is how
  // a CMAF segment (and so an HLS segment's first part) begins.
  std::vector<uint8_t>
  fragment(const std::vector<std::vector<PhCmafSample>> &samples,
           bool segmentStart);

  // A recording: fragments while it is being written, an ordinary MP4 once it
  // is finished. It starts with recordingStart(), goes on with fragments and
  // ends with recordingIndex(), a moov that covers all of them. Then the
  // sixteen bytes at kRecordingData are replaced by recordingData(), which
  // makes everything between them and the index one mdat. A file that never
  // got that far is a fragmented MP4 and plays as one.
  static constexpr uint64_t kRecordingData = 28;
  std::vector<uint8_t> recordingStart() const;
  std::vector<uint8_t>
  recordingIndex(const std::vector<PhMp4SampleTable> &tables) const;
  static std::vector<uint8_t> recordingData(uint64_t indexOffset);

private:
  std::vector<PhCmafTrack> _tracks;
  uint32_t _sequence = 0;
};
