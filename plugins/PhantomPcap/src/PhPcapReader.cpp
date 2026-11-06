#include "PhPcapReader.hpp"
#include "PhPcapWriter.hpp"
#include <PhFilePath.hpp>
#include <cstdio>
#include <format>
#include <fstream>
#include <pcap/pcap.h>
#include <type_traits>

namespace {

constexpr uint32_t kPcapngMagic = 0x0A0D0D0A; // the same read either way round

int64_t fileTell(FILE *file) {
#ifdef _WIN32
  return _ftelli64(file);
#else
  return ftello(file);
#endif
}

bool fileSeek(FILE *file, int64_t position) {
#ifdef _WIN32
  return _fseeki64(file, position, SEEK_SET) == 0;
#else
  return fseeko(file, static_cast<off_t>(position), SEEK_SET) == 0;
#endif
}

// tv_sec is 32 bits signed on Windows and the file's field 32 bits unsigned, so
// past 2038 it reads as negative there.
int64_t stampNs(const pcap_pkthdr &header) {
  using Seconds = std::make_unsigned_t<decltype(header.ts.tv_sec)>;
  return static_cast<int64_t>(static_cast<Seconds>(header.ts.tv_sec)) *
             1000000000 +
         static_cast<int64_t>(header.ts.tv_usec);
}

} // namespace

struct PhPcapReader::Impl {
  std::filesystem::path path;
  pcap_t *handle = nullptr;
  bool seekable = false;
  int64_t firstFrame = -1;
  std::string damage;

  void closeHandle() {
    if (handle)
      pcap_close(handle);
    handle = nullptr;
  }

  bool openHandle(std::string &why) {
    char error[PCAP_ERRBUF_SIZE] = {};
    const std::string file = PhFilePath::toUtf8(path);
    handle = pcap_open_offline_with_tstamp_precision(
        file.c_str(), PCAP_TSTAMP_PRECISION_NANO, error);
    if (!handle) {
      why = std::format("Could not read {}: {}", file, error);
      return false;
    }
    firstFrame = seekable ? fileTell(pcap_file(handle)) : -1;
    return true;
  }
};

PhPcapReader::PhPcapReader() : _impl(std::make_unique<Impl>()) {}
PhPcapReader::~PhPcapReader() { close(); }

bool PhPcapReader::open(const std::filesystem::path &path, std::string &why) {
  close();
  phPcapPrepareLibrary();

  // libpcap takes "-" as the standard input, which would wait for ever.
  if (path.empty() || path == "-") {
    why = "No capture to read.";
    return false;
  }
  uint32_t magic = 0;
  {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
      why = std::format("Could not read {}: no such file, or it is in use.",
                        PhFilePath::toUtf8(path));
      return false;
    }
    file.read(reinterpret_cast<char *>(&magic), sizeof(magic));
  }
  _impl->path = path;
  _impl->seekable = magic != kPcapngMagic;
  return _impl->openHandle(why);
}

void PhPcapReader::close() {
  _impl->closeHandle();
  _impl->damage.clear();
}

bool PhPcapReader::isOpen() const { return _impl->handle != nullptr; }

int PhPcapReader::linkType() const {
  return _impl->handle ? pcap_datalink(_impl->handle) : 0;
}

bool PhPcapReader::next(PhPcapFrame &frame) {
  if (!_impl->handle)
    return false;
  pcap_pkthdr *header = nullptr;
  const u_char *data = nullptr;
  const int result = pcap_next_ex(_impl->handle, &header, &data);
  if (result == 1) {
    frame.timeNs = stampNs(*header);
    frame.linkType = pcap_datalink(_impl->handle);
    frame.data = data;
    frame.captured = header->caplen;
    frame.wireLength = header->len;
    return true;
  }
  if (result == PCAP_ERROR)
    _impl->damage = pcap_geterr(_impl->handle);
  return false;
}

const std::string &PhPcapReader::damage() const { return _impl->damage; }

bool PhPcapReader::canSeek() const { return _impl->handle && _impl->seekable; }

int64_t PhPcapReader::tell() const {
  return canSeek() ? fileTell(pcap_file(_impl->handle)) : -1;
}

bool PhPcapReader::seek(int64_t position) {
  return canSeek() && fileSeek(pcap_file(_impl->handle), position);
}

bool PhPcapReader::rewind(std::string &why) {
  _impl->damage.clear();
  if (canSeek() && fileSeek(pcap_file(_impl->handle), _impl->firstFrame))
    return true;
  _impl->closeHandle();
  return _impl->openHandle(why);
}

struct PhPcapFilter::Impl {
  bpf_program program{};
  bool compiled = false;
};

PhPcapFilter::PhPcapFilter() : _impl(std::make_unique<Impl>()) {}
PhPcapFilter::~PhPcapFilter() { clear(); }

void PhPcapFilter::clear() {
  if (_impl->compiled)
    pcap_freecode(&_impl->program);
  _impl->compiled = false;
}

bool PhPcapFilter::compile(const std::string &expression, int linkType,
                           std::string &why) {
  clear();
  if (expression.empty())
    return true;
  pcap_t *dead = pcap_open_dead(linkType, PhPcapWriter::kMaxSnapLength);
  if (!dead) {
    why = "libpcap could not compile a filter.";
    return false;
  }
  const bool ok = pcap_compile(dead, &_impl->program, expression.c_str(), 1,
                               PCAP_NETMASK_UNKNOWN) == 0;
  if (ok)
    _impl->compiled = true;
  else
    why = std::format("Filter \"{}\": {}", expression, pcap_geterr(dead));
  pcap_close(dead);
  return ok;
}

bool PhPcapFilter::matches(const PhPcapFrame &frame) const {
  if (!_impl->compiled)
    return true;
  pcap_pkthdr header{};
  header.caplen = static_cast<bpf_u_int32>(frame.captured);
  header.len = static_cast<bpf_u_int32>(frame.wireLength);
  return pcap_offline_filter(&_impl->program, &header, frame.data) != 0;
}
