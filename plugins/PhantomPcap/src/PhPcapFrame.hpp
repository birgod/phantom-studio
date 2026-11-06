#pragma once

#include <cstddef>
#include <cstdint>

// One frame of a capture, whole, as it was on the wire: nothing is taken apart
// until something that needs a part asks for it, so a sink can send the frame
// itself as easily as the datagram in it.
struct PhPcapFrame {
  int64_t timeNs = 0; // since the Unix epoch, as the capture stamped it
  int linkType = 0;   // DLT_*: what `data` starts with
  // Good until whoever handed this over moves on.
  const uint8_t *data = nullptr;
  size_t captured = 0; // bytes in `data`
  // Bytes on the wire: more than `captured` when the capture cut it short.
  size_t wireLength = 0;
};

// libpcap reads a file name in the local code page on Windows unless told
// otherwise, and the engine's paths are UTF-8 everywhere. Before any file is
// opened.
void phPcapPrepareLibrary();

struct pcap_pkthdr;

// A header's stamp in nanoseconds. `nanoseconds` says what its tv_usec holds,
// which is whatever the handle it came from was opened for.
int64_t phPcapStampNs(const pcap_pkthdr &header, bool nanoseconds);
