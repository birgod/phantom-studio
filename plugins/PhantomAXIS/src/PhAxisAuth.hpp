#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

// HTTP authentication as AXIS cameras ask for it (VAPIX): Digest by default
// since AXIS OS 10, Basic where the camera is set to allow it. The camera's
// challenge comes in a 401's WWW-Authenticate; each request then carries an
// Authorization answering it.

// MD5 of `data` as 32 lower-case hex digits (RFC 1321).
std::string phAxisMd5Hex(std::string_view data);

// Base64, padded (RFC 4648).
std::string phAxisBase64(std::string_view data);

struct PhAxisChallenge {
  // "Digest" or "Basic", as the camera wrote it.
  std::string scheme;
  // realm, nonce, qop, opaque, algorithm..., names lower-case.
  std::map<std::string, std::string> params;

  bool digest() const;
  bool basic() const;
};

// A WWW-Authenticate header's challenge; none when it is neither Digest nor
// Basic. Quoted values may hold commas.
std::optional<PhAxisChallenge> phAxisParseChallenge(std::string_view header);

// Why a challenge cannot be answered (Digest with an algorithm other than
// MD5 / MD5-sess, or a qop other than auth); empty when it can.
std::string phAxisUnanswerable(const PhAxisChallenge &challenge);

// The Authorization header's value for `method` on `uri` (the path and
// query, as sent): Basic, or Digest with the request count `nc` and the
// client nonce `cnonce` (RFC 2617 / 7616, MD5).
std::string phAxisAuthorization(const PhAxisChallenge &challenge,
                                const std::string &user,
                                const std::string &password,
                                const std::string &method,
                                const std::string &uri, uint32_t nc,
                                const std::string &cnonce);
