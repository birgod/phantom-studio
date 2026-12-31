#pragma once

#include "core/PhGeometry.hpp"
#include "math/PhExpression.hpp"
#include "reflection/PhApi.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A formula worked out for each point, corner, face or copy of a geometry:
// "position.y > 0.5", "random * 0.2". It reads by name
//
//   the columns it has, of the part itself, or else of what that is made of or
//   is in: a face has the mean of its points, a point that of its faces
//   position, normal       where it is, and the way it faces
//   index, count           which it is, and of how many: random(index) is a
//                          number of its own
//   area                   of a face
//
// and what else is given by name. A column goes before what is given.
class PH_API PhGeometryFormula {
public:
  using Given = std::map<std::string, PhExpressionValue, std::less<>>;

  explicit PhGeometryFormula(std::string_view text);

  // Why it cannot be read; empty when it can.
  const std::string &error() const { return _formula.error(); }
  const std::vector<std::string> &names() const { return _formula.names(); }

  // One number each; nothing, with why in `error`, where a name is none or a
  // vector comes out.
  std::optional<std::vector<float>> numbers(const PhGeometry &geometry,
                                            PhGeometryPart part,
                                            const Given &given,
                                            std::string *error) const;
  // As wide as what comes out.
  std::optional<PhGeometry::Values> values(const PhGeometry &geometry,
                                           PhGeometryPart part,
                                           const Given &given,
                                           std::string *error) const;

private:
  std::optional<std::vector<PhExpressionValue>>
  evaluated(const PhGeometry &geometry, PhGeometryPart part, const Given &given,
            std::string *error) const;

  PhExpression _formula;
};
