#pragma once

#include <core/PhImage.hpp>
#include <media/PhMediaStreamEncoder.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

// Movies made by the engine's own encoder, for a test to play: an MP4 of one
// video track and nothing else, so that no ffmpeg is needed.
namespace PhTestMovies {

using Bytes = std::vector<uint8_t>;

inline void put(Bytes &to, uint64_t value, int bytes) {
  for (int i = bytes - 1; i >= 0; --i)
    to.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

inline Bytes box(std::string_view name, std::initializer_list<Bytes> parts) {
  Bytes made;
  size_t size = 8;
  for (const Bytes &part : parts)
    size += part.size();
  put(made, size, 4);
  made.insert(made.end(), name.begin(), name.end());
  for (const Bytes &part : parts)
    made.insert(made.end(), part.begin(), part.end());
  return made;
}

// Numbers one after another: {value, bytes}.
struct Field {
  uint64_t value;
  int bytes;
};
inline Bytes fields(std::initializer_list<Field> all) {
  Bytes made;
  for (const Field &field : all)
    put(made, field.value, field.bytes);
  return made;
}

// `picture` (NV12 for H.264, P010 for HEVC) `count` times over, 30 a second,
// by what it says its YUV is. False when there is no encoder for it here.
inline bool write(const std::filesystem::path &path, const PhImage &picture,
                  int count = 30) {
  const bool hevc = picture.format() == PhPixelFormat::P010;
  PhMediaStreamEncoder encoder;
  PhMediaStreamEncoder::VideoConfig config;
  config.codec = hevc ? PhMediaVideoCodec::HEVC : PhMediaVideoCodec::H264;
  if (hevc)
    config.profile = PhMediaVideoProfile::HevcMain10;
  config.width = picture.width();
  config.height = picture.height();
  config.inputFormat = picture.format();
  config.color = picture.colorSpace();
  config.yuv = picture.yuvEncoding();
  config.maxBFrames = 0;
  config.bitstream = PhMediaBitstream::LengthPrefixed;
  if (!encoder.openVideo(config))
    return false;

  std::vector<PhMediaPacket> packets;
  const auto drain = [&] {
    PhMediaPacket packet;
    PhMediaStreamResult result;
    while ((result = encoder.receive(packet)) == PhMediaStreamResult::Ok)
      packets.push_back(std::move(packet));
    return result != PhMediaStreamResult::Error;
  };
  for (int i = 0; i < count; ++i)
    if (encoder.sendVideo(picture, i / 30.0) != PhMediaStreamResult::Ok ||
        !drain())
      return false;
  if (!encoder.flush() || !drain() || packets.empty())
    return false;
  const Bytes setup = encoder.info().extraData;
  if (setup.empty())
    return false;

  constexpr uint32_t kRate = 90000, kEach = kRate / 30;
  const uint32_t length = kEach * static_cast<uint32_t>(packets.size());
  const auto width = static_cast<uint64_t>(picture.width());
  const auto height = static_cast<uint64_t>(picture.height());
  const Bytes brand = {'i', 's', 'o', 'm'};
  const Bytes start = box(
      "ftyp", {brand, fields({{512, 4}}), brand, Bytes{'m', 'p', '4', '1'}});
  Bytes pictures, sizes, keys;
  uint32_t keyCount = 0;
  for (size_t i = 0; i < packets.size(); ++i) {
    pictures.insert(pictures.end(), packets[i].data.begin(),
                    packets[i].data.end());
    put(sizes, packets[i].data.size(), 4);
    if (packets[i].keyframe) {
      put(keys, i + 1, 4);
      ++keyCount;
    }
  }
  const Bytes matrix =
      fields({{0x10000, 4}, {0, 12}, {0x10000, 4}, {0, 12}, {0x40000000, 4}});
  const Bytes entry = box(
      hevc ? "hvc1" : "avc1",
      {fields({{0, 6}, {1, 2}, {0, 16}, {width, 2}, {height, 2}}),
       fields({{0x480000, 4}, {0x480000, 4}, {0, 4}, {1, 2}}), Bytes(32, 0),
       fields({{24, 2}, {0xffff, 2}}), box(hevc ? "hvcC" : "avcC", {setup})});
  const Bytes table = box(
      "stbl",
      {box("stsd", {fields({{0, 4}, {1, 4}}), entry}),
       box("stts", {fields({{0, 4}, {1, 4}, {packets.size(), 4}, {kEach, 4}})}),
       box("stss", {fields({{0, 4}, {keyCount, 4}}), keys}),
       box("stsc",
           {fields({{0, 4}, {1, 4}, {1, 4}, {packets.size(), 4}, {1, 4}})}),
       box("stsz", {fields({{0, 4}, {0, 4}, {packets.size(), 4}}), sizes}),
       // One chunk: all of mdat, after its header.
       box("stco", {fields({{0, 4}, {1, 4}, {start.size() + 8, 4}})})});
  const Bytes media =
      box("mdia",
          {box("mdhd", {fields({{0, 4},
                                {0, 8},
                                {kRate, 4},
                                {length, 4},
                                {0x55c4, 2},
                                {0, 2}})}),
           box("hdlr", {fields({{0, 8}}), Bytes{'v', 'i', 'd', 'e'},
                        fields({{0, 13}})}),
           box("minf",
               {box("vmhd", {fields({{1, 4}, {0, 8}})}),
                box("dinf", {box("dref", {fields({{0, 4}, {1, 4}}),
                                          box("url ", {fields({{1, 4}})})})}),
                table})});
  const Bytes movie = box(
      "moov",
      {box("mvhd", {fields({{0, 4},
                            {0, 8},
                            {kRate, 4},
                            {length, 4},
                            {0x10000, 4},
                            {0x100, 2},
                            {0, 10}}),
                    matrix, Bytes(24, 0), fields({{2, 4}})}),
       box("trak",
           {box("tkhd",
                {fields({{7, 4}, {0, 8}, {1, 4}, {0, 4}, {length, 4}, {0, 16}}),
                 matrix, fields({{width << 16, 4}, {height << 16, 4}})}),
            media})});
  std::ofstream file(path, std::ios::binary);
  for (const Bytes &part : {start, box("mdat", {pictures}), movie})
    file.write(reinterpret_cast<const char *>(part.data()),
               static_cast<std::streamsize>(part.size()));
  return file.good();
}

// All of one luma code (of 8 bits, or of 10 for P010), without colour.
inline PhImage grey(int code, PhPixelFormat format = PhPixelFormat::NV12,
                    int size = 256) {
  PhImage image(size, size, format);
  image.setYuvEncoding({PhYuvMatrix::BT709, false});
  const size_t luma = static_cast<size_t>(size) * size;
  if (format == PhPixelFormat::P010) {
    auto *samples = reinterpret_cast<uint16_t *>(image.data());
    for (size_t i = 0; i < image.totalBytes() / 2; ++i)
      samples[i] = static_cast<uint16_t>((i < luma ? code : 512) << 6);
  } else {
    for (size_t i = 0; i < image.totalBytes(); ++i)
      image.data()[i] = static_cast<uint8_t>(i < luma ? code : 128);
  }
  return image;
}

} // namespace PhTestMovies
