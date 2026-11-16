#pragma once

#include <string>

#include <pcap/pcap.h>

// libpcap's capturing half, as a table of functions.
//
// Reading and writing files is the libpcap linked into this module, on every
// platform. Capturing is not, on Windows: that build has no driver to talk to,
// and the one driver there is, Npcap, may not be redistributed. So the user
// installs it, and its own wpcap.dll is opened at run time. Without it the
// module still loads and still plays captures; only recording says why not.
//
// What comes from one half never goes to the other: a pcap_t from this table is
// not one the linked functions may be handed. Only frames cross.
struct PhPcapApi {
  int (*findalldevs)(pcap_if_t **, char *);
  void (*freealldevs)(pcap_if_t *);
  pcap_t *(*create)(const char *, char *);
  int (*set_snaplen)(pcap_t *, int);
  int (*set_promisc)(pcap_t *, int);
  int (*set_timeout)(pcap_t *, int);
  int (*set_buffer_size)(pcap_t *, int);
  int (*set_tstamp_type)(pcap_t *, int);
  int (*set_tstamp_precision)(pcap_t *, int);
  int (*get_tstamp_precision)(pcap_t *);
  int (*activate)(pcap_t *);
  char *(*geterr)(pcap_t *);
  const char *(*statustostr)(int);
  void (*close)(pcap_t *);
  int (*datalink)(pcap_t *);
  int (*compile)(pcap_t *, bpf_program *, const char *, int, bpf_u_int32);
  int (*setfilter)(pcap_t *, bpf_program *);
  void (*freecode)(bpf_program *);
  int (*next_ex)(pcap_t *, pcap_pkthdr **, const u_char **);
  void (*breakloop)(pcap_t *);
  int (*setnonblock)(pcap_t *, int, char *);
  int (*stats)(pcap_t *, pcap_stat *);
  int (*sendpacket)(pcap_t *, const u_char *, int);
};

// The table, or null and why not. Asked again after a failure: Npcap can be
// installed while the program runs. From any thread.
const PhPcapApi *phPcapLiveApi(std::string &why);
