#include "PhCmafMuxer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>

namespace {

// Big-endian box writing. begin() leaves the size to end(), which patches it
// once the box's contents are known.
class Writer {
public:
  explicit Writer(std::vector<uint8_t> &out) : _out(out) {}

  size_t begin(const char *type) {
    const size_t at = _out.size();
    u32(0);
    bytes(type, 4);
    return at;
  }
  size_t beginFull(const char *type, uint8_t version, uint32_t flags) {
    const size_t at = begin(type);
    u8(version);
    u24(flags);
    return at;
  }
  void end(size_t at) { patch32(at, static_cast<uint32_t>(_out.size() - at)); }

  void u8(uint8_t v) { _out.push_back(v); }
  void u16(uint16_t v) {
    u8(static_cast<uint8_t>(v >> 8));
    u8(static_cast<uint8_t>(v));
  }
  void u24(uint32_t v) {
    u8(static_cast<uint8_t>(v >> 16));
    u16(static_cast<uint16_t>(v));
  }
  void u32(uint32_t v) {
    u16(static_cast<uint16_t>(v >> 16));
    u16(static_cast<uint16_t>(v));
  }
  void u64(uint64_t v) {
    u32(static_cast<uint32_t>(v >> 32));
    u32(static_cast<uint32_t>(v));
  }
  void zeros(size_t n) { _out.insert(_out.end(), n, 0); }
  void bytes(const void *data, size_t n) {
    const auto *p = static_cast<const uint8_t *>(data);
    _out.insert(_out.end(), p, p + n);
  }
  void patch32(size_t at, uint32_t v) {
    _out[at] = static_cast<uint8_t>(v >> 24);
    _out[at + 1] = static_cast<uint8_t>(v >> 16);
    _out[at + 2] = static_cast<uint8_t>(v >> 8);
    _out[at + 3] = static_cast<uint8_t>(v);
  }
  size_t size() const { return _out.size(); }

  void matrix() {
    const uint32_t m[9] = {0x00010000, 0, 0, 0,         0x00010000,
                           0,          0, 0, 0x40000000};
    for (uint32_t v : m)
      u32(v);
  }

private:
  std::vector<uint8_t> &_out;
};

void descriptor(Writer &w, uint8_t tag, size_t length) {
  w.u8(tag);
  // Four-byte length form, as most muxers write it: always valid.
  w.u8(static_cast<uint8_t>(0x80 | ((length >> 21) & 0x7f)));
  w.u8(static_cast<uint8_t>(0x80 | ((length >> 14) & 0x7f)));
  w.u8(static_cast<uint8_t>(0x80 | ((length >> 7) & 0x7f)));
  w.u8(static_cast<uint8_t>(length & 0x7f));
}

void esds(Writer &w, const std::vector<uint8_t> &asc) {
  const size_t specific = 5 + asc.size();
  const size_t decoderConfig = 13 + specific;
  const size_t sl = 5 + 1;
  const size_t es = 3 + (5 + decoderConfig) + sl;
  const size_t box = w.beginFull("esds", 0, 0);
  descriptor(w, 0x03, es);
  w.u16(0); // ES_ID
  w.u8(0);  // flags
  descriptor(w, 0x04, decoderConfig);
  w.u8(0x40); // MPEG-4 audio
  w.u8(0x15); // audio stream
  w.u24(0);   // buffer size
  w.u32(0);   // max bitrate
  w.u32(0);   // average bitrate
  descriptor(w, 0x05, asc.size());
  w.bytes(asc.data(), asc.size());
  descriptor(w, 0x06, 1);
  w.u8(0x02);
  w.end(box);
}

// ISO/IEC 23091-2 code points, as the colr box and the HEVC VUI carry them.
uint16_t primariesCode(PhColorPrimaries primaries) {
  return primaries == PhColorPrimaries::BT2020 ? 9 : 1;
}

uint16_t transferCode(PhColorTransfer transfer) {
  switch (transfer) {
  case PhColorTransfer::Pq:
    return 16;
  case PhColorTransfer::Hlg:
    return 18;
  default:
    return 1;
  }
}

uint16_t chromaticity(double v) {
  return static_cast<uint16_t>(
      std::clamp(std::lround(v / 0.00002), 0l, 50000l));
}

uint32_t luminance(double nits) {
  return static_cast<uint32_t>(
      std::clamp(std::llround(nits / 0.0001), 0ll, 0xffffffffll));
}

uint16_t lightLevel(float nits) {
  return static_cast<uint16_t>(std::clamp(std::lround(nits), 0l, 65535l));
}

// colr (nclx), mdcv and clli: how an HDR track says what its samples are.
void hdrBoxes(Writer &w, const PhCmafTrack &t) {
  const size_t colr = w.begin("colr");
  w.bytes("nclx", 4);
  w.u16(primariesCode(t.color.primaries));
  w.u16(transferCode(t.color.transfer));
  w.u16(t.color.primaries == PhColorPrimaries::BT2020 ? 9 : 1); // matrix
  w.u8(0);                                                      // limited range
  w.end(colr);

  // SMPTE ST 2086 as HEVC's SEI orders it: green, blue, red, then white.
  const PhHdrMasteringPrimaries display =
      phHdrMasteringPrimaries(t.hdr.masteringDisplay);
  const size_t mdcv = w.begin("mdcv");
  for (const PhChromaticity &c :
       {display.green, display.blue, display.red, display.white}) {
    w.u16(chromaticity(c.x));
    w.u16(chromaticity(c.y));
  }
  w.u32(luminance(t.hdr.maxMasteringLuminance));
  w.u32(luminance(t.hdr.minMasteringLuminance));
  w.end(mdcv);

  // Zero is "not known" for either; left out when neither is.
  if (t.hdr.maxContentLightLevel > 0.0f ||
      t.hdr.maxFrameAverageLightLevel > 0.0f) {
    const size_t clli = w.begin("clli");
    w.u16(lightLevel(t.hdr.maxContentLightLevel));
    w.u16(lightLevel(t.hdr.maxFrameAverageLightLevel));
    w.end(clli);
  }
}

void sampleEntry(Writer &w, const PhCmafTrack &t) {
  if (t.video) {
    const bool hevc = t.codec == PhMediaVideoCodec::HEVC;
    const size_t entry = w.begin(hevc ? "hvc1" : "avc1");
    w.zeros(6);
    w.u16(1); // data_reference_index
    w.zeros(16);
    w.u16(static_cast<uint16_t>(t.width));
    w.u16(static_cast<uint16_t>(t.height));
    w.u32(0x00480000); // 72 dpi
    w.u32(0x00480000);
    w.u32(0);
    w.u16(1);    // frame_count
    w.zeros(32); // compressor name
    w.u16(0x0018);
    w.u16(0xffff);
    const size_t config = w.begin(hevc ? "hvcC" : "avcC");
    w.bytes(t.config.data(), t.config.size());
    w.end(config);
    if (t.color.isHdr())
      hdrBoxes(w, t);
    w.end(entry);
    return;
  }
  const size_t mp4a = w.begin("mp4a");
  w.zeros(6);
  w.u16(1);
  w.zeros(8);
  w.u16(static_cast<uint16_t>(t.channels));
  w.u16(16);
  w.u16(0);
  w.u16(0);
  w.u32(static_cast<uint32_t>(t.sampleRate) << 16);
  esds(w, t.config);
  w.end(mp4a);
}

constexpr uint32_t kMovieTimescale = 1000;

uint64_t mediaDuration(const PhMp4SampleTable &table) {
  uint64_t sum = 0;
  for (const auto &s : table.samples)
    sum += s.duration;
  return sum;
}

// Where a track's first sample is in the movie; before its start, negative.
int64_t movieStart(const PhCmafTrack &t, const PhMp4SampleTable *table) {
  return (table ? table->start : 0) - t.lead;
}

uint64_t inMovieTime(uint64_t ticks, uint32_t timescale) {
  return (ticks * kMovieTimescale + timescale / 2) / timescale;
}

// The entry count of a table whose rows are counted while they are written.
class Rows {
public:
  Rows(Writer &w, const char *type) : _w(w), _box(w.beginFull(type, 0, 0)) {
    _field = w.size();
    w.u32(0);
  }
  void add() { ++_count; }
  void end() {
    _w.patch32(_field, _count);
    _w.end(_box);
  }

private:
  Writer &_w;
  size_t _box;
  size_t _field = 0;
  uint32_t _count = 0;
};

void sampleTables(Writer &w, const PhMp4SampleTable &table) {
  const auto &samples = table.samples;
  // Runs of one value, for the tables that hold (count, value) rows.
  const auto runs = [&](const char *type, auto value) {
    Rows rows(w, type);
    for (size_t at = 0; at < samples.size();) {
      size_t end = at + 1;
      while (end < samples.size() && value(samples[end]) == value(samples[at]))
        ++end;
      w.u32(static_cast<uint32_t>(end - at));
      w.u32(static_cast<uint32_t>(value(samples[at])));
      rows.add();
      at = end;
    }
    rows.end();
  };
  runs("stts", [](const auto &s) { return s.duration; });
  if (std::any_of(samples.begin(), samples.end(),
                  [](const auto &s) { return s.ctsOffset != 0; }))
    runs("ctts", [](const auto &s) { return s.ctsOffset; });
  // Without this table every sample is a sync sample.
  if (!std::all_of(samples.begin(), samples.end(),
                   [](const auto &s) { return s.keyframe; })) {
    Rows rows(w, "stss");
    for (size_t i = 0; i < samples.size(); ++i)
      if (samples[i].keyframe) {
        w.u32(static_cast<uint32_t>(i + 1));
        rows.add();
      }
    rows.end();
  }
  Rows stsc(w, "stsc");
  for (size_t i = 0; i < table.chunks.size(); ++i)
    if (i == 0 || table.chunks[i].samples != table.chunks[i - 1].samples) {
      w.u32(static_cast<uint32_t>(i + 1));
      w.u32(table.chunks[i].samples);
      w.u32(1); // sample description
      stsc.add();
    }
  stsc.end();
  const size_t stsz = w.beginFull("stsz", 0, 0);
  w.u32(0);
  w.u32(static_cast<uint32_t>(samples.size()));
  for (const auto &s : samples)
    w.u32(s.size);
  w.end(stsz);
  const size_t co64 = w.beginFull("co64", 0, 0);
  w.u32(static_cast<uint32_t>(table.chunks.size()));
  for (const auto &c : table.chunks)
    w.u64(c.offset);
  w.end(co64);
}

// A track whose priming is skipped by an edit list says that each of its
// samples needs the one before it to be decoded. Without this Core Media takes
// the edit list for one that knows nothing of the priming, and skips another
// 2112 samples.
bool saysPreRoll(const PhCmafTrack &t) { return !t.video && t.lead > 0; }

void preRollDescription(Writer &w) {
  const size_t sgpd = w.beginFull("sgpd", 1, 0);
  w.bytes("roll", 4);
  w.u32(2); // bytes of a description
  w.u32(1);
  w.u16(0xffff); // one sample back
  w.end(sgpd);
}

// The next `samples` of a track, in its index or in a fragment.
void preRollSamples(Writer &w, size_t samples) {
  const size_t sbgp = w.beginFull("sbgp", 0, 0);
  w.bytes("roll", 4);
  w.u32(1);
  w.u32(static_cast<uint32_t>(samples));
  w.u32(1); // the description above
  w.end(sbgp);
}

// Without a table the samples are in fragments, and the duration is unknown.
void trak(Writer &w, const PhCmafTrack &t, uint32_t id,
          const PhMp4SampleTable *table = nullptr) {
  const uint64_t media = table ? mediaDuration(*table) : 0;
  const int64_t start = movieStart(t, table);
  const uint64_t end = static_cast<uint64_t>(
      std::max<int64_t>(0, start + static_cast<int64_t>(media)));
  const size_t trak = w.begin("trak");
  const size_t tkhd = w.beginFull("tkhd", 0, 0x000003); // enabled, in movie
  w.u32(0);
  w.u32(0);
  w.u32(id);
  w.u32(0);
  w.u32(static_cast<uint32_t>(inMovieTime(end, t.timescale)));
  w.zeros(8);
  w.u16(0);                    // layer
  w.u16(t.video ? 0 : 1);      // alternate group
  w.u16(t.video ? 0 : 0x0100); // volume
  w.u16(0);
  w.matrix();
  w.u32(t.video ? static_cast<uint32_t>(t.width) << 16 : 0);
  w.u32(t.video ? static_cast<uint32_t>(t.height) << 16 : 0);
  w.end(tkhd);

  // A track that starts after the movie does.
  if (start > 0) {
    const size_t edts = w.begin("edts");
    const size_t elst = w.beginFull("elst", 0, 0);
    w.u32(2);
    w.u32(static_cast<uint32_t>(
        inMovieTime(static_cast<uint64_t>(start), t.timescale)));
    w.u32(0xffffffff); // nothing
    w.u32(0x00010000);
    w.u32(static_cast<uint32_t>(inMovieTime(media, t.timescale)));
    w.u32(0);
    w.u32(0x00010000);
    w.end(elst);
    w.end(edts);
  } else if (start < 0) {
    // One whose beginning is not played. In fragments the length is not known
    // yet, which 0 says.
    const size_t edts = w.begin("edts");
    const size_t elst = w.beginFull("elst", 0, 0);
    w.u32(1);
    w.u32(static_cast<uint32_t>(inMovieTime(end, t.timescale)));
    w.u32(static_cast<uint32_t>(-start));
    w.u32(0x00010000);
    w.end(elst);
    w.end(edts);
  }

  const size_t mdia = w.begin("mdia");
  // 64-bit where there is a duration: at 90 kHz, 32 bits are thirteen hours.
  const size_t mdhd = w.beginFull("mdhd", table ? 1 : 0, 0);
  const auto time = [&](uint64_t v) {
    if (table)
      w.u64(v);
    else
      w.u32(static_cast<uint32_t>(v));
  };
  time(0);
  time(0);
  w.u32(t.timescale);
  time(media);
  w.u16(0x55c4); // "und"
  w.u16(0);
  w.end(mdhd);
  const size_t hdlr = w.beginFull("hdlr", 0, 0);
  w.u32(0);
  w.bytes(t.video ? "vide" : "soun", 4);
  w.zeros(12);
  const char *name = t.video ? "VideoHandler" : "SoundHandler";
  w.bytes(name, std::strlen(name) + 1);
  w.end(hdlr);

  const size_t minf = w.begin("minf");
  if (t.video) {
    const size_t vmhd = w.beginFull("vmhd", 0, 1);
    w.zeros(8);
    w.end(vmhd);
  } else {
    const size_t smhd = w.beginFull("smhd", 0, 0);
    w.zeros(4);
    w.end(smhd);
  }
  const size_t dinf = w.begin("dinf");
  const size_t dref = w.beginFull("dref", 0, 0);
  w.u32(1);
  const size_t url = w.beginFull("url ", 0, 1); // self-contained
  w.end(url);
  w.end(dref);
  w.end(dinf);

  const size_t stbl = w.begin("stbl");
  const size_t stsd = w.beginFull("stsd", 0, 0);
  w.u32(1);
  sampleEntry(w, t);
  w.end(stsd);
  if (table) {
    sampleTables(w, *table);
  } else {
    for (const char *empty : {"stts", "stsc", "stco"}) {
      const size_t box = w.beginFull(empty, 0, 0);
      w.u32(0);
      w.end(box);
    }
    const size_t stsz = w.beginFull("stsz", 0, 0);
    w.u32(0);
    w.u32(0);
    w.end(stsz);
  }
  if (saysPreRoll(t)) {
    preRollDescription(w);
    if (table)
      preRollSamples(w, table->samples.size());
  }
  w.end(stbl);
  w.end(minf);
  w.end(mdia);
  w.end(trak);
}

void fileType(Writer &w, const char *major,
              std::initializer_list<const char *> brands) {
  const size_t ftyp = w.begin("ftyp");
  w.bytes(major, 4);
  w.u32(0);
  for (const char *brand : brands)
    w.bytes(brand, 4);
  w.end(ftyp);
}

// With `tables` the whole movie is in them; without, it is in fragments.
void movie(Writer &w, const std::vector<PhCmafTrack> &tracks,
           const std::vector<PhMp4SampleTable> *tables = nullptr) {
  uint64_t duration = 0;
  if (tables)
    for (size_t i = 0; i < tracks.size(); ++i) {
      const int64_t end = movieStart(tracks[i], &(*tables)[i]) +
                          static_cast<int64_t>(mediaDuration((*tables)[i]));
      duration =
          std::max(duration,
                   inMovieTime(static_cast<uint64_t>(std::max<int64_t>(0, end)),
                               tracks[i].timescale));
    }
  const size_t moov = w.begin("moov");
  const size_t mvhd = w.beginFull("mvhd", 0, 0);
  w.u32(0);
  w.u32(0);
  w.u32(kMovieTimescale);
  w.u32(static_cast<uint32_t>(duration));
  w.u32(0x00010000); // rate
  w.u16(0x0100);     // volume
  w.zeros(10);
  w.matrix();
  w.zeros(24);
  w.u32(static_cast<uint32_t>(tracks.size() + 1)); // next track ID
  w.end(mvhd);
  for (size_t i = 0; i < tracks.size(); ++i)
    // A finished file names no track that has nothing in it.
    if (!tables || !(*tables)[i].samples.empty())
      trak(w, tracks[i], static_cast<uint32_t>(i + 1),
           tables ? &(*tables)[i] : nullptr);
  if (!tables) {
    const size_t mvex = w.begin("mvex");
    for (size_t i = 0; i < tracks.size(); ++i) {
      const size_t trex = w.beginFull("trex", 0, 0);
      w.u32(static_cast<uint32_t>(i + 1));
      w.u32(1);
      w.u32(0);
      w.u32(0);
      w.u32(0);
      w.end(trex);
    }
    w.end(mvex);
  }
  w.end(moov);
}

constexpr uint32_t kSyncSample = 0x02000000;    // depends on nothing
constexpr uint32_t kNonSyncSample = 0x01010000; // depends on others, not sync

} // namespace

PhCmafMuxer::PhCmafMuxer(std::vector<PhCmafTrack> tracks)
    : _tracks(std::move(tracks)) {}

std::vector<uint8_t> PhCmafMuxer::initSegment() const {
  std::vector<uint8_t> out;
  Writer w(out);
  fileType(w, "iso6", {"iso6", "cmfc", "mp41"});
  movie(w, _tracks);
  return out;
}

std::vector<uint8_t> PhCmafMuxer::recordingStart() const {
  std::vector<uint8_t> out;
  Writer w(out);
  fileType(w, "isom", {"isom", "iso6", "mp41"});
  // Room for the header of a 64-bit mdat.
  const size_t room = w.begin("free");
  w.zeros(8);
  w.end(room);
  movie(w, _tracks);
  return out;
}

std::vector<uint8_t>
PhCmafMuxer::recordingIndex(const std::vector<PhMp4SampleTable> &tables) const {
  std::vector<uint8_t> out;
  Writer w(out);
  movie(w, _tracks, &tables);
  return out;
}

std::vector<uint8_t> PhCmafMuxer::recordingData(uint64_t indexOffset) {
  std::vector<uint8_t> out;
  Writer w(out);
  w.u32(1); // the size follows the type
  w.bytes("mdat", 4);
  w.u64(indexOffset - kRecordingData);
  return out;
}

void PhMp4SampleTable::add(const std::vector<PhCmafSample> &list,
                           uint64_t offset) {
  if (list.empty())
    return;
  if (samples.empty())
    start = list.front().dts;
  chunks.push_back({offset, static_cast<uint32_t>(list.size())});
  for (const PhCmafSample &s : list) {
    if (!samples.empty())
      samples.back().duration =
          static_cast<uint32_t>(std::max<int64_t>(0, s.dts - _lastDts));
    samples.push_back({static_cast<uint32_t>(s.data.size()), s.duration,
                       s.ctsOffset, s.keyframe});
    _lastDts = s.dts;
  }
}

std::vector<uint8_t>
PhCmafMuxer::fragment(const std::vector<std::vector<PhCmafSample>> &samples,
                      bool segmentStart) {
  std::vector<uint8_t> out;
  Writer w(out);
  if (segmentStart) {
    const size_t styp = w.begin("styp");
    w.bytes("msdh", 4);
    w.u32(0);
    for (const char *brand : {"msdh", "msix", "cmfc"})
      w.bytes(brand, 4);
    w.end(styp);
  }

  const size_t moofStart = w.size();
  const size_t moof = w.begin("moof");
  const size_t mfhd = w.beginFull("mfhd", 0, 0);
  w.u32(++_sequence);
  w.end(mfhd);
  // trun data offsets are patched once the moof's size is known.
  std::vector<std::pair<size_t, size_t>>
      offsets; // (field position, mdat offset)
  size_t mdatBytes = 0;
  for (size_t t = 0; t < samples.size() && t < _tracks.size(); ++t) {
    const auto &list = samples[t];
    if (list.empty())
      continue;
    const size_t traf = w.begin("traf");
    const size_t tfhd =
        w.beginFull("tfhd", 0, 0x020000); // default-base-is-moof
    w.u32(static_cast<uint32_t>(t + 1));
    w.end(tfhd);
    const size_t tfdt = w.beginFull("tfdt", 1, 0);
    w.u64(static_cast<uint64_t>(list.front().dts));
    w.end(tfdt);
    if (saysPreRoll(_tracks[t]))
      preRollSamples(w, list.size());
    // data offset, duration, size, flags, composition offset per sample
    const size_t trun = w.beginFull(
        "trun", 1, 0x000001 | 0x000100 | 0x000200 | 0x000400 | 0x000800);
    w.u32(static_cast<uint32_t>(list.size()));
    offsets.emplace_back(w.size(), mdatBytes);
    w.u32(0);
    for (const auto &s : list) {
      w.u32(s.duration);
      w.u32(static_cast<uint32_t>(s.data.size()));
      w.u32(_tracks[t].video ? (s.keyframe ? kSyncSample : kNonSyncSample)
                             : kSyncSample);
      w.u32(static_cast<uint32_t>(s.ctsOffset));
      mdatBytes += s.data.size();
    }
    w.end(trun);
    w.end(traf);
  }
  w.end(moof);
  const size_t moofSize = w.size() - moofStart;
  for (const auto &[field, offset] : offsets)
    w.patch32(field, static_cast<uint32_t>(moofSize + 8 + offset));

  w.u32(static_cast<uint32_t>(mdatBytes + 8));
  w.bytes("mdat", 4);
  for (size_t t = 0; t < samples.size() && t < _tracks.size(); ++t)
    for (const auto &s : samples[t])
      w.bytes(s.data.data(), s.data.size());
  return out;
}
