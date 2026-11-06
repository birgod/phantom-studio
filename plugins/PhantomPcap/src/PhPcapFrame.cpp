#include "PhPcapFrame.hpp"
#include <PhLog.hpp>
#include <mutex>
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
