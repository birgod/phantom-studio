#pragma once

#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

enum class PhScrambleOrder {
  Forward,
  Backward,
  Random,
};

// A text whose letters are any others until, one after the other, each comes to
// be its own: a departure board, a code being cracked. How far it is comes in
// at "progress", from 0 to 1, and nothing goes by the clock, so that the same
// progress is the same text in every take. Spaces and new lines stay.
class PH_API PhScrambleTextNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScrambleTextNode();
  ~PhScrambleTextNode() override;

  // What the letters are taken from. Empty: the text's own.
  const std::string &characters() const;
  void setCharacters(const std::string &characters);
  // How much of the way each is another before it is itself. 1 has all of them
  // there from the start; at 0 each appears as itself, as typed.
  float scrambled() const;
  void setScrambled(float part);
  // How often a letter is changed for another on the whole way.
  int changes() const;
  void setChanges(int count);
  PhScrambleOrder order() const;
  void setOrder(PhScrambleOrder order);
  int seed() const;
  void setSeed(int seed);

  void process() override;
};
