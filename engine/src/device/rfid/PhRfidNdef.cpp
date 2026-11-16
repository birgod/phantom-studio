#include "device/rfid/PhRfidNdef.hpp"

#include <cstdint>

namespace {

// NFC Forum URI prefixes. The record stores an index into this table and the
// remainder of the string, so "https://example.com" costs one byte more than
// "example.com" does.
const std::vector<std::string> &uriPrefixes() {
  static const std::vector<std::string> kPrefixes = {
      "",
      "http://www.",
      "https://www.",
      "http://",
      "https://",
      "tel:",
      "mailto:",
      "ftp://anonymous:anonymous@",
      "ftp://ftp.",
      "ftps://",
      "sftp://",
      "smb://",
      "nfs://",
      "ftp://",
      "dav://",
      "news:",
      "telnet://",
      "imap:",
      "rtsp://",
      "urn:",
      "pop:",
      "sip:",
      "sips:",
      "tftp:",
      "btspp://",
      "btl2cap://",
      "btgoep://",
      "tcpobex://",
      "irdaobex://",
      "file://",
      "urn:epc:id:",
      "urn:epc:tag:",
      "urn:epc:pat:",
      "urn:epc:raw:",
      "urn:epc:",
      "urn:nfc:",
  };
  return kPrefixes;
}

constexpr unsigned char kTnfEmpty = 0x00;
constexpr unsigned char kTnfWellKnown = 0x01;
constexpr unsigned char kTnfMime = 0x02;
constexpr unsigned char kTnfExternal = 0x04;

constexpr unsigned char kFlagMessageBegin = 0x80;
constexpr unsigned char kFlagMessageEnd = 0x40;
constexpr unsigned char kFlagShortRecord = 0x10;
constexpr unsigned char kFlagIdLength = 0x08;

constexpr unsigned char kTlvNull = 0x00;
constexpr unsigned char kTlvNdef = 0x03;
constexpr unsigned char kTlvTerminator = 0xFE;

unsigned char byteAt(const std::string &bytes, size_t index) {
  return static_cast<unsigned char>(bytes[index]);
}

// What the record is, from the type-name-format and the type. The kind is a
// reading of those two, not a third thing stored beside them.
PhNdefKind kindOf(unsigned char tnf, const std::string &type) {
  switch (tnf) {
  case kTnfEmpty:
    return PhNdefKind::Empty;
  case kTnfWellKnown:
    if (type == "T")
      return PhNdefKind::Text;
    if (type == "U")
      return PhNdefKind::Uri;
    return PhNdefKind::Unknown;
  case kTnfMime:
    return PhNdefKind::Mime;
  case kTnfExternal:
    return PhNdefKind::External;
  default:
    return PhNdefKind::Unknown;
  }
}

unsigned char tnfOf(PhNdefKind kind) {
  switch (kind) {
  case PhNdefKind::Empty:
    return kTnfEmpty;
  case PhNdefKind::Text:
  case PhNdefKind::Uri:
    return kTnfWellKnown;
  case PhNdefKind::Mime:
    return kTnfMime;
  case PhNdefKind::External:
    return kTnfExternal;
  case PhNdefKind::Unknown:
    break;
  }
  return 0x05; // Unknown
}

void appendUint32(std::string &out, uint32_t value) {
  out.push_back(static_cast<char>((value >> 24) & 0xFF));
  out.push_back(static_cast<char>((value >> 16) & 0xFF));
  out.push_back(static_cast<char>((value >> 8) & 0xFF));
  out.push_back(static_cast<char>(value & 0xFF));
}

} // namespace

std::string phNdefText(const PhNdefRecord &record) {
  if (record.kind != PhNdefKind::Text || record.payload.empty())
    return {};
  const size_t languageLength = byteAt(record.payload, 0) & 0x3F;
  if (record.payload.size() < 1 + languageLength)
    return {};
  return record.payload.substr(1 + languageLength);
}

std::string phNdefLanguage(const PhNdefRecord &record) {
  if (record.kind != PhNdefKind::Text || record.payload.empty())
    return {};
  const size_t languageLength = byteAt(record.payload, 0) & 0x3F;
  if (record.payload.size() < 1 + languageLength)
    return {};
  return record.payload.substr(1, languageLength);
}

std::string phNdefUri(const PhNdefRecord &record) {
  if (record.kind != PhNdefKind::Uri || record.payload.empty())
    return {};
  const size_t prefix = byteAt(record.payload, 0);
  const std::string &expanded =
      prefix < uriPrefixes().size() ? uriPrefixes()[prefix] : uriPrefixes()[0];
  return expanded + record.payload.substr(1);
}

PhNdefRecord phNdefMakeText(const std::string &text,
                            const std::string &language) {
  // The status byte is UTF-8 (bit 7 clear) plus the language length; a language
  // longer than the six bits it gets is not one.
  const std::string tag =
      language.size() <= 0x3F ? language : std::string("en");
  PhNdefRecord record;
  record.kind = PhNdefKind::Text;
  record.type = "T";
  record.payload.push_back(static_cast<char>(tag.size()));
  record.payload += tag;
  record.payload += text;
  return record;
}

PhNdefRecord phNdefMakeUri(const std::string &uri) {
  // Longest matching prefix, so "https://www.x" costs one byte rather than
  // twelve. Index 0 (no prefix) always matches, so there is always an answer.
  size_t best = 0;
  size_t bestLength = 0;
  for (size_t i = 1; i < uriPrefixes().size(); ++i) {
    const std::string &prefix = uriPrefixes()[i];
    if (prefix.size() > bestLength &&
        uri.compare(0, prefix.size(), prefix) == 0) {
      best = i;
      bestLength = prefix.size();
    }
  }
  PhNdefRecord record;
  record.kind = PhNdefKind::Uri;
  record.type = "U";
  record.payload.push_back(static_cast<char>(best));
  record.payload += uri.substr(bestLength);
  return record;
}

bool phNdefParseMessage(const std::string &bytes, PhNdefMessage &message) {
  PhNdefMessage parsed;
  size_t at = 0;
  while (at < bytes.size()) {
    const unsigned char header = byteAt(bytes, at++);
    if (at > bytes.size())
      return false;

    if (at >= bytes.size())
      return false;
    const size_t typeLength = byteAt(bytes, at++);

    size_t payloadLength = 0;
    if (header & kFlagShortRecord) {
      if (at >= bytes.size())
        return false;
      payloadLength = byteAt(bytes, at++);
    } else {
      if (at + 4 > bytes.size())
        return false;
      for (int i = 0; i < 4; ++i)
        payloadLength = (payloadLength << 8) | byteAt(bytes, at++);
    }

    size_t idLength = 0;
    if (header & kFlagIdLength) {
      if (at >= bytes.size())
        return false;
      idLength = byteAt(bytes, at++);
    }

    if (at + typeLength + idLength + payloadLength > bytes.size())
      return false;

    PhNdefRecord record;
    record.type = bytes.substr(at, typeLength);
    at += typeLength;
    record.id = bytes.substr(at, idLength);
    at += idLength;
    record.payload = bytes.substr(at, payloadLength);
    at += payloadLength;
    record.kind = kindOf(header & 0x07, record.type);
    parsed.records.push_back(std::move(record));

    if (header & kFlagMessageEnd)
      break;
  }

  if (parsed.records.empty())
    return false;
  message = std::move(parsed);
  return true;
}

std::string phNdefBuildMessage(const PhNdefMessage &message) {
  std::string out;
  for (size_t i = 0; i < message.records.size(); ++i) {
    const PhNdefRecord &record = message.records[i];
    const bool shortRecord = record.payload.size() < 256;

    unsigned char header = tnfOf(record.kind);
    if (i == 0)
      header |= kFlagMessageBegin;
    if (i + 1 == message.records.size())
      header |= kFlagMessageEnd;
    if (shortRecord)
      header |= kFlagShortRecord;
    if (!record.id.empty())
      header |= kFlagIdLength;

    out.push_back(static_cast<char>(header));
    out.push_back(static_cast<char>(record.type.size()));
    if (shortRecord)
      out.push_back(static_cast<char>(record.payload.size()));
    else
      appendUint32(out, static_cast<uint32_t>(record.payload.size()));
    if (!record.id.empty())
      out.push_back(static_cast<char>(record.id.size()));
    out += record.type;
    out += record.id;
    out += record.payload;
  }
  return out;
}

bool phNdefParseType2(const std::string &memory, PhNdefMessage &message) {
  // The capability container says whether this tag was ever formatted for
  // NDEF. Without the check, an unformatted tag's serial number parses as
  // whatever the first byte happens to mean.
  if (memory.size() < phNdefType2UserOffset ||
      byteAt(memory, 12) != phNdefType2Magic)
    return false;

  size_t at = phNdefType2UserOffset;
  while (at < memory.size()) {
    const unsigned char tag = byteAt(memory, at++);
    if (tag == kTlvTerminator)
      return false; // reached the end without finding a message
    if (tag == kTlvNull)
      continue; // padding, one byte, no length

    if (at >= memory.size())
      return false;
    size_t length = byteAt(memory, at++);
    if (length == 0xFF) { // three-byte form
      if (at + 2 > memory.size())
        return false;
      length = (static_cast<size_t>(byteAt(memory, at)) << 8) |
               byteAt(memory, at + 1);
      at += 2;
    }
    if (at + length > memory.size())
      return false;

    if (tag == kTlvNdef)
      return phNdefParseMessage(memory.substr(at, length), message);
    at += length; // lock control, memory control, proprietary: skip
  }
  return false;
}

std::string phNdefBuildType2(const PhNdefMessage &message) {
  const std::string body = phNdefBuildMessage(message);
  std::string out;
  out.push_back(static_cast<char>(kTlvNdef));
  if (body.size() < 0xFF) {
    out.push_back(static_cast<char>(body.size()));
  } else {
    out.push_back(static_cast<char>(0xFF));
    out.push_back(static_cast<char>((body.size() >> 8) & 0xFF));
    out.push_back(static_cast<char>(body.size() & 0xFF));
  }
  out += body;
  out.push_back(static_cast<char>(kTlvTerminator));
  return out;
}
