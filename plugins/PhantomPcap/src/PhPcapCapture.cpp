#include "PhPcapCapture.hpp"

#include "PhPcapApi.hpp"

#include <format>

namespace {

// How long a read waits for frames to collect, and so how late they are at
// most.
constexpr int kReadTimeoutMs = 100;

std::string labelOf(const pcap_if_t &device) {
  std::string label = device.description && *device.description
                          ? device.description
                          : device.name;
  // A choice is one line, with a tab before its label.
  for (char &c : label)
    if (c == '\t' || c == '\n' || c == '\r')
      c = ' ';
  if ((device.flags & PCAP_IF_CONNECTION_STATUS) ==
      PCAP_IF_CONNECTION_STATUS_DISCONNECTED)
    label += " (not connected)";
  return label;
}

std::string describeFailure(const PhPcapApi &api, pcap_t *handle, int status,
                            const std::string &device) {
  switch (status) {
  case PCAP_ERROR_NO_SUCH_DEVICE:
    return std::format("There is no interface {} here: choose another.",
                       device);
  case PCAP_ERROR_PERM_DENIED:
  case PCAP_ERROR_PROMISC_PERM_DENIED:
    return std::format(
        "No permission to capture on {}. On Windows, Npcap may have been "
        "installed for administrators only; on Linux, the program needs "
        "CAP_NET_RAW; on macOS, access to /dev/bpf*. ({})",
        device, api.geterr(handle));
  case PCAP_ERROR_IFACE_NOT_UP:
    return std::format("The interface {} is not up.", device);
  default:
    return std::format("Cannot capture on {}: {} ({})", device,
                       api.statustostr(status), api.geterr(handle));
  }
}

} // namespace

std::vector<PhPcapDevice> phPcapDevices(const PhPcapApi &api,
                                        std::string &why) {
  std::vector<PhPcapDevice> devices;
  char error[PCAP_ERRBUF_SIZE] = {};
  pcap_if_t *all = nullptr;
  if (api.findalldevs(&all, error) != 0) {
    why = error;
    return devices;
  }
  for (const pcap_if_t *device = all; device; device = device->next)
    devices.push_back({device->name, labelOf(*device),
                       (device->flags & PCAP_IF_LOOPBACK) != 0});
  api.freealldevs(all);
  return devices;
}

PhPcapCapture::PhPcapCapture(const PhPcapApi &api) : _api(api) {}
PhPcapCapture::~PhPcapCapture() { close(); }

bool PhPcapCapture::open(const Settings &settings, std::string &why) {
  close();
  _warning.clear();
  _error.clear();

  char error[PCAP_ERRBUF_SIZE] = {};
  _handle = _api.create(settings.device.c_str(), error);
  if (!_handle) {
    why = std::format("Cannot capture on {}: {}", settings.device, error);
    return false;
  }
  _api.set_snaplen(_handle, settings.snapLength);
  _api.set_promisc(_handle, settings.promiscuous ? 1 : 0);
  _api.set_timeout(_handle, kReadTimeoutMs);
  _api.set_buffer_size(_handle, settings.bufferBytes);
  // Where it cannot, get_tstamp_precision says so below.
  _api.set_tstamp_precision(_handle, PCAP_TSTAMP_PRECISION_NANO);
#ifdef _WIN32
  // The system clock's precise time for each frame, where the driver offers it.
  // Refused, it keeps its default, which is still a good stamp.
  _api.set_tstamp_type(_handle, PCAP_TSTAMP_HOST_HIPREC);
#endif

  const int status = _api.activate(_handle);
  if (status < 0) {
    why = describeFailure(_api, _handle, status, settings.device);
    close();
    return false;
  }
  if (status > 0)
    _warning =
        std::format("{} ({})", _api.statustostr(status), _api.geterr(_handle));

  if (!settings.filter.empty()) {
    bpf_program program{};
    if (_api.compile(_handle, &program, settings.filter.c_str(), 1,
                     PCAP_NETMASK_UNKNOWN) != 0) {
      why = std::format("Filter \"{}\": {}", settings.filter,
                        _api.geterr(_handle));
      close();
      return false;
    }
    const int result = _api.setfilter(_handle, &program);
    _api.freecode(&program);
    if (result != 0) {
      why = std::format("Filter \"{}\": {}", settings.filter,
                        _api.geterr(_handle));
      close();
      return false;
    }
  }

  _nanoseconds =
      _api.get_tstamp_precision(_handle) == PCAP_TSTAMP_PRECISION_NANO;
  _snapLength = settings.snapLength;
  return true;
}

void PhPcapCapture::close() {
  if (_handle)
    _api.close(_handle);
  _handle = nullptr;
}

int PhPcapCapture::linkType() const {
  return _handle ? _api.datalink(_handle) : 0;
}

int PhPcapCapture::snapLength() const { return _snapLength; }
const std::string &PhPcapCapture::warning() const { return _warning; }
const std::string &PhPcapCapture::error() const { return _error; }

PhPcapCapture::Read PhPcapCapture::next(PhPcapFrame &frame) {
  pcap_pkthdr *header = nullptr;
  const u_char *data = nullptr;
  const int result = _api.next_ex(_handle, &header, &data);
  switch (result) {
  case 1:
    frame.timeNs = phPcapStampNs(*header, _nanoseconds);
    frame.linkType = _api.datalink(_handle);
    frame.data = data;
    frame.captured = header->caplen;
    frame.wireLength = header->len;
    return Read::Frame;
  case 0:
    return Read::Idle;
  case PCAP_ERROR_BREAK:
    return Read::Stopped;
  default:
    _error = _api.geterr(_handle);
    return Read::Failed;
  }
}

void PhPcapCapture::breakLoop() {
#ifdef _WIN32
  // Not on Windows, where it would lose frames. A read that wakes to find the
  // flag set, with a batch just taken from the driver and none of it handed
  // over yet, returns without keeping its place (pcap-npf.c, pcap_read_npf),
  // and that batch is gone: the driver has counted it received, so nothing says
  // so. The read timeout always holds there, so next() comes back without being
  // asked.
#else
  if (_handle)
    _api.breakloop(_handle);
#endif
}

void PhPcapCapture::stopWaiting() {
  char error[PCAP_ERRBUF_SIZE] = {};
  if (_handle)
    _api.setnonblock(_handle, 1, error);
}

bool PhPcapCapture::send(const uint8_t *frame, size_t size) {
  if (!_handle)
    return false;
  if (_api.sendpacket(_handle, frame, static_cast<int>(size)) == 0)
    return true;
  _error = _api.geterr(_handle);
  return false;
}

PhPcapCapture::Stats PhPcapCapture::stats() {
  Stats out;
  pcap_stat counts{};
  if (_handle && _api.stats(_handle, &counts) == 0) {
    out.received = counts.ps_recv;
    out.droppedByKernel = counts.ps_drop;
    out.droppedByInterface = counts.ps_ifdrop;
  }
  return out;
}
