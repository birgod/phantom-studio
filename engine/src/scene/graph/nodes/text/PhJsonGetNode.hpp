#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <optional>
#include <string>

// One value out of JSON text, by a path: "rows[0].zone", "0.zone",
// "choices[0].message.content". Keys are separated by dots, an array's
// element is [n] or a number between dots; a leading "$" is allowed. What
// databases, HTTP replies and agents answer is JSON, and a graph mostly needs
// one value of it.
class PH_API PhJsonGetNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhJsonGetNode();
  ~PhJsonGetNode() override;

  const std::string &path() const;
  void setPath(const std::string &path);

  void process() override;
};

// The value at `path` in `json`: a string, number or bool as itself, null as
// an empty value, an object or array as its JSON text. Nothing when the text
// is not JSON or the path leads nowhere.
PH_API std::optional<PhVariant> phJsonGet(const std::string &json,
                                          const std::string &path);
