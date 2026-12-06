#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <functional>
#include <memory>
#include <string>

// How Format Text writes each value into its pattern.
enum class PhTextEncoding {
  None,
  // Percent-encoded, for a URL's query.
  Url,
  // A JSON value: a text quoted and escaped, a number or a bool as it is,
  // nothing as null. Gluing a text in by hand breaks at its first quote.
  Json,
  // Text in HTML: & < > " ' escaped and line breaks as <br>, so a value
  // cannot add markup (a mail's body).
  Html,
};

// Text made from a pattern and up to four values: "{a}" in the pattern is the
// value on `a` as text, "{b}" the one on `b`, and so on; "{{" and "}}" are
// braces. A whole number reads without a decimal point. `encode` writes each
// value for where it goes: Url percent-encodes it, for a URL's query
//
//   http://localhost:8080/api/insertAction?type={a}&category={b}&count=1
//
// Json writes it as a JSON value, for a body to send:
//
//   {"zone": {a}, "count": {b}, "at": {"x": {c}}}
//
// and Html escapes it, for a mail's HTML: <p>Welcome, {a}!</p>
//
// A Json pattern's braces are its own: "}}" there closes two objects.
class PH_API PhFormatTextNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFormatTextNode();
  ~PhFormatTextNode() override;

  const std::string &getFormat() const;
  void setFormat(const std::string &format);
  PhTextEncoding getEncode() const;
  void setEncode(PhTextEncoding encode);

  void process() override;
};

// The pattern with each "{name}" replaced by `values(name)`, and with
// `escapes`, "{{" and "}}" by braces. A name the function does not know stays
// as it was written.
PH_API std::string phFormatText(
    const std::string &pattern,
    const std::function<bool(const std::string &, std::string &)> &values,
    bool escapes = true);

// Percent-encoded for a URL's query (RFC 3986: all but A-Z a-z 0-9 - . _ ~).
PH_API std::string phUrlEncode(const std::string &text);
// Text for HTML: & < > " ' as entities, each line break as <br>.
PH_API std::string phHtmlEscape(const std::string &text);
