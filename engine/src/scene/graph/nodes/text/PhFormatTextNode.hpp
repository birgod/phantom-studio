#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <functional>
#include <memory>
#include <string>

// Text made from a pattern and up to four values: "{a}" in the pattern is the
// value on `a` as text, "{b}" the one on `b`, and so on; "{{" and "}}" are
// braces. A whole number reads without a decimal point. With urlEncode, each
// value is percent-encoded first, for a value put into a URL's query:
//
//   http://localhost:8080/api/insertAction?type={a}&category={b}&count=1
//
// into an HTTP Request's `url`.
class PH_API PhFormatTextNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFormatTextNode();
  ~PhFormatTextNode() override;

  const std::string &getFormat() const;
  void setFormat(const std::string &format);
  bool getUrlEncode() const;
  void setUrlEncode(bool encode);

  void process() override;
};

// The pattern with each "{name}" replaced by `values(name)`, "{{" and "}}" by
// braces. A name the function does not know stays as it was written.
PH_API std::string phFormatText(
    const std::string &pattern,
    const std::function<bool(const std::string &, std::string &)> &values);

// Percent-encoded for a URL's query (RFC 3986: all but A-Z a-z 0-9 - . _ ~).
PH_API std::string phUrlEncode(const std::string &text);
