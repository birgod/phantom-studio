#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Internet mail as it travels (RFC 5322, MIME: RFC 2045-2047, 2231): written
// for SMTP and read from IMAP. Text is UTF-8 on this side; what was in other
// character sets on the wire comes out UTF-8.

struct PH_API PhMailAddress {
  std::string name;    // "Lobby", may be empty
  std::string address; // "lobby@example.com"

  // "Lobby <lobby@example.com>", or the bare address without a name.
  std::string toString() const;
  bool operator==(const PhMailAddress &) const = default;
};

struct PH_API PhMailAttachment {
  std::string name;
  std::string contentType = "application/octet-stream";
  std::string data; // the bytes
  // Set for a part the HTML shows (<img src="cid:...">), kept inline.
  std::string contentId;
};

struct PH_API PhMailMessage {
  PhMailAddress from;
  std::vector<PhMailAddress> to;
  std::vector<PhMailAddress> cc;
  // Given to the server only: never written into the message.
  std::vector<PhMailAddress> bcc;
  std::vector<PhMailAddress> replyTo;
  std::string subject;
  std::string text;
  std::string html;
  std::vector<PhMailAttachment> attachments;

  // Without angle brackets. Written: made up when empty.
  std::string messageId;
  std::string inReplyTo;
  std::vector<std::string> references;
  // Seconds since the epoch; written: now when 0. Read: 0 when unreadable.
  int64_t date = 0;

  // Read: every header in order, its value unfolded and decoded. Written:
  // added after the ones above (a name the writer sets itself is skipped).
  std::vector<std::pair<std::string, std::string>> headers;

  // The first header of that name (any case), or empty.
  std::string header(std::string_view name) const;
};

// The message as sent: CRLF lines, 7-bit, headers first. Values that go in a
// header lose their CR and LF, so text from a graph or a model cannot add
// headers of its own.
PH_API std::string phWriteMime(const PhMailMessage &message);
PH_API PhMailMessage phReadMime(std::string_view raw);

// "A <a@x>, \"B, C\" <b@x>, c@x" as addresses; display names decoded.
PH_API std::vector<PhMailAddress> phParseMailAddresses(std::string_view text);
// An address that can be given to a server: one @, no spaces or brackets.
PH_API bool phIsMailAddress(std::string_view address);
// A header value with its encoded words (=?charset?B?...?=) read.
PH_API std::string phDecodeMailHeader(std::string_view value);
// A header value as encoded words where it needs them (anything not ASCII).
PH_API std::string phEncodeMailHeader(std::string_view value);
// The text an HTML body says, for a reader that wants words: tags dropped,
// blocks and breaks as new lines, entities read.
PH_API std::string phHtmlToText(std::string_view html);
// A new Message-ID (without brackets) in the domain of `fromAddress`.
PH_API std::string phMakeMessageId(std::string_view fromAddress);
// The media type a file's name says: "photo.JPG" -> "image/jpeg";
// application/octet-stream for one it does not know.
PH_API std::string phContentTypeFor(std::string_view fileName);
// RFC 5322 dates: "Sat, 06 Dec 2026 12:34:56 +0900" <-> seconds since the
// epoch. Parsing gives 0 for what it cannot read.
PH_API std::string phFormatMailDate(int64_t seconds);
PH_API int64_t phParseMailDate(std::string_view text);
