#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Text with values in it: "{{order.customer.name}}" in `format` is that part
// of what is on the input `order`, which is there because the text names it.
// `encode` writes each value for where the text goes: Url for a URL's query
//
//   http://localhost:8080/api/insertAction?type={{type}}&count=1
//
// Json for a body to send
//
//   {"zone": {{zone}}, "note": "seen at {{time}}"}
//
// and Html for a mail's HTML: <p>Welcome, {{name}}!</p>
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
