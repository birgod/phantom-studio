#include "PhPcapApi.hpp"

#ifdef _WIN32

#include <core/PhLog.hpp>

#include <format>
#include <mutex>

#include <windows.h>

namespace {

constexpr const char *kInstallNpcap =
    "Recording needs Npcap, which is installed separately: https://npcap.com";

// Npcap's own folder, by full path: never "wpcap.dll" by name, which would take
// whatever an old WinPcap or the working directory happens to offer. Its
// Packet.dll is beside it, and nothing else is looked for outside System32.
HMODULE openWpcap() {
  wchar_t system[MAX_PATH];
  const UINT length = GetSystemDirectoryW(system, MAX_PATH);
  if (length == 0 || length >= MAX_PATH)
    return nullptr;
  const std::wstring path = std::wstring(system) + L"\\Npcap\\wpcap.dll";
  return LoadLibraryExW(path.c_str(), nullptr,
                        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                            LOAD_LIBRARY_SEARCH_SYSTEM32);
}

template <typename Function>
bool find(HMODULE module, const char *name, Function &function,
          std::string &missing) {
  function = reinterpret_cast<Function>(GetProcAddress(module, name));
  if (function)
    return true;
  missing = name;
  return false;
}

bool fill(HMODULE module, PhPcapApi &api, std::string &missing) {
  return find(module, "pcap_findalldevs", api.findalldevs, missing) &&
         find(module, "pcap_freealldevs", api.freealldevs, missing) &&
         find(module, "pcap_create", api.create, missing) &&
         find(module, "pcap_set_snaplen", api.set_snaplen, missing) &&
         find(module, "pcap_set_promisc", api.set_promisc, missing) &&
         find(module, "pcap_set_timeout", api.set_timeout, missing) &&
         find(module, "pcap_set_buffer_size", api.set_buffer_size, missing) &&
         find(module, "pcap_set_tstamp_type", api.set_tstamp_type, missing) &&
         find(module, "pcap_set_tstamp_precision", api.set_tstamp_precision,
              missing) &&
         find(module, "pcap_get_tstamp_precision", api.get_tstamp_precision,
              missing) &&
         find(module, "pcap_activate", api.activate, missing) &&
         find(module, "pcap_geterr", api.geterr, missing) &&
         find(module, "pcap_statustostr", api.statustostr, missing) &&
         find(module, "pcap_close", api.close, missing) &&
         find(module, "pcap_datalink", api.datalink, missing) &&
         find(module, "pcap_compile", api.compile, missing) &&
         find(module, "pcap_setfilter", api.setfilter, missing) &&
         find(module, "pcap_freecode", api.freecode, missing) &&
         find(module, "pcap_next_ex", api.next_ex, missing) &&
         find(module, "pcap_breakloop", api.breakloop, missing) &&
         find(module, "pcap_setnonblock", api.setnonblock, missing) &&
         find(module, "pcap_stats", api.stats, missing) &&
         find(module, "pcap_sendpacket", api.sendpacket, missing);
}

} // namespace

const PhPcapApi *phPcapLiveApi(std::string &why) {
  static std::mutex mutex;
  static PhPcapApi api{};
  static bool ready = false;

  std::lock_guard lock(mutex);
  if (ready)
    return &api;

  // Stays open for the life of the process: it keeps nothing running once its
  // handles are closed, and an unload here would have to know they all were.
  HMODULE module = openWpcap();
  if (!module) {
    why = kInstallNpcap;
    return nullptr;
  }
  std::string missing;
  if (!fill(module, api, missing)) {
    why = std::format("This Npcap is too old (it has no {}). {}", missing,
                      kInstallNpcap);
    FreeLibrary(module);
    return nullptr;
  }
  // Adapter names and error messages in UTF-8, as everything here is. An older
  // Npcap without it gives them in the local code page, and still captures.
  using InitFunction = int (*)(unsigned int, char *);
  if (const auto init =
          reinterpret_cast<InitFunction>(GetProcAddress(module, "pcap_init"))) {
    char error[PCAP_ERRBUF_SIZE];
    if (init(PCAP_CHAR_ENC_UTF_8, error) != 0)
      PH_LOG_WARN("pcap: Npcap will not speak UTF-8: {}", error);
  }
  ready = true;
  return &api;
}

#else

// Elsewhere the kernel has what capturing needs, and the linked libpcap is it.
const PhPcapApi *phPcapLiveApi(std::string &) {
  static const PhPcapApi api = {
      pcap_findalldevs,
      pcap_freealldevs,
      pcap_create,
      pcap_set_snaplen,
      pcap_set_promisc,
      pcap_set_timeout,
      pcap_set_buffer_size,
      pcap_set_tstamp_type,
      pcap_set_tstamp_precision,
      pcap_get_tstamp_precision,
      pcap_activate,
      pcap_geterr,
      pcap_statustostr,
      pcap_close,
      pcap_datalink,
      pcap_compile,
      pcap_setfilter,
      pcap_freecode,
      pcap_next_ex,
      pcap_breakloop,
      pcap_setnonblock,
      pcap_stats,
      pcap_sendpacket,
  };
  return &api;
}

#endif
