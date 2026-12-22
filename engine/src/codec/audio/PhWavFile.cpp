#include "codec/audio/PhWavFile.hpp"

#include "os/PhFilePath.hpp"

#include <algorithm>
#include <bit>
#include <filesystem>
#include <fstream>
#include <vector>

namespace {

constexpr uint32_t kHeaderBytes = 58; // RIFF, fmt with no extension, fact, data
constexpr uint64_t kMostBytes = 0xfffffff0ull - kHeaderBytes;

void put(std::vector<char> &out, uint32_t value, int bytes) {
  for (int i = 0; i < bytes; ++i)
    out.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
}
void put(std::vector<char> &out, const char *tag) {
  out.insert(out.end(), tag, tag + 4);
}

} // namespace

struct PhWavFile::Impl {
  std::ofstream file;
  int channels = 0;
  int sampleRate = 0;
  uint64_t frames = 0;
  uint64_t stated = 0; // frames the header tells of
  std::vector<char> bytes;

  uint64_t frameBytes() const { return static_cast<uint64_t>(channels) * 4; }

  void writeHeader() {
    const auto data = static_cast<uint32_t>(frames * frameBytes());
    std::vector<char> header;
    put(header, "RIFF");
    put(header, kHeaderBytes - 8 + data, 4);
    put(header, "WAVE");
    put(header, "fmt ");
    put(header, 18, 4);
    put(header, 3, 2); // float
    put(header, static_cast<uint32_t>(channels), 2);
    put(header, static_cast<uint32_t>(sampleRate), 4);
    put(header, static_cast<uint32_t>(sampleRate * frameBytes()), 4);
    put(header, static_cast<uint32_t>(frameBytes()), 2);
    put(header, 32, 2);
    put(header, 0, 2);
    put(header, "fact");
    put(header, 4, 4);
    put(header, static_cast<uint32_t>(frames), 4);
    put(header, "data");
    put(header, data, 4);
    file.seekp(0);
    file.write(header.data(), static_cast<std::streamsize>(header.size()));
    file.seekp(0, std::ios::end);
    file.flush();
    stated = frames;
  }
};

PhWavFile::PhWavFile() : _impl(std::make_unique<Impl>()) {}

PhWavFile::~PhWavFile() { close(); }

bool PhWavFile::open(const std::string &path, int channels, int sampleRate) {
  close();
  if (path.empty() || channels <= 0 || channels > 0xffff || sampleRate <= 0)
    return false;
  const std::filesystem::path file = PhFilePath::resolve(path);
  std::error_code ignored;
  std::filesystem::create_directories(file.parent_path(), ignored);
  _impl->file.clear();
  _impl->file.open(file, std::ios::binary | std::ios::trunc);
  if (!_impl->file)
    return false;
  _impl->channels = channels;
  _impl->sampleRate = sampleRate;
  _impl->frames = 0;
  _impl->writeHeader();
  return static_cast<bool>(_impl->file);
}

bool PhWavFile::isOpen() const { return _impl->file.is_open(); }

bool PhWavFile::write(const float *samples, size_t frames) {
  if (!isOpen() || !samples)
    return false;
  if ((_impl->frames + frames) * _impl->frameBytes() > kMostBytes)
    return false;
  _impl->bytes.clear();
  for (size_t i = 0; i < frames * static_cast<size_t>(_impl->channels); ++i)
    put(_impl->bytes, std::bit_cast<uint32_t>(samples[i]), 4);
  _impl->file.write(_impl->bytes.data(),
                    static_cast<std::streamsize>(_impl->bytes.size()));
  if (!_impl->file)
    return false;
  _impl->frames += frames;
  if (_impl->frames - _impl->stated >= static_cast<uint64_t>(_impl->sampleRate))
    _impl->writeHeader();
  return static_cast<bool>(_impl->file);
}

uint64_t PhWavFile::frames() const { return _impl->frames; }

bool PhWavFile::close() {
  if (!isOpen())
    return true;
  _impl->file.clear();
  _impl->writeHeader();
  const bool written = static_cast<bool>(_impl->file);
  _impl->file.close();
  return written;
}
