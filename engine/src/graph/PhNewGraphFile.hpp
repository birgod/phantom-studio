#pragma once

#include "graph/PhGraph.hpp"
#include "math/PhVector.hpp"

#include <string>

class PhGraphNode;

// What the file of a new graph holds, whose first nodes may be a plugin's. One
// that is not on makes none: what stands for its nodes (PhAbsentGraphNode) is
// written in their place, and they are there once it is.
class PhNewGraphFile {
public:
  explicit PhNewGraphFile(const std::string &family);

  PhGraphNode &add(const std::string &type, const PhVector2f &position);
  void connect(PhGraphNode &from, const std::string &output, PhGraphNode &to,
               const std::string &input);

  std::string text() const;

private:
  PhGraph _graph;
};
