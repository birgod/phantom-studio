#include "PhPcapFrame.hpp"

#include <core/PhLog.hpp>

#include <mutex>
#include <type_traits>

#include <pcap/pcap.h>

void phPcapPrepareLibrary() {
#ifdef _WIN32
  static std::once_flag once;
  std::call_once(once, [] {
    char error[PCAP_ERRBUF_SIZE];
    if (pcap_init(PCAP_CHAR_ENC_UTF_8, error) != 0)
      PH_LOG_WARN("pcap: libpcap will not read UTF-8 paths: {}", error);
  });
#endif
}

// tv_sec is 32 bits signed on Windows and a file's field 32 bits unsigned, so
// past 2038 it reads as negative there.
int64_t phPcapStampNs(const pcap_pkthdr &header, bool nanoseconds) {
  using Seconds = std::make_unsigned_t<decltype(header.ts.tv_sec)>;
  return static_cast<int64_t>(static_cast<Seconds>(header.ts.tv_sec)) *
             1000000000 +
         static_cast<int64_t>(header.ts.tv_usec) * (nanoseconds ? 1 : 1000);
}
