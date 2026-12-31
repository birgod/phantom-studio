#include "graph/nodes/text/PhScrambleTextNode.hpp"

#include "audio/dsp/PhAudioChance.hpp"
#include "core/PhCodePoints.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// The letters of a text, each with the marks on it, and what is between them.
struct Piece {
  std::u32string_view text;
  int letter = -1; // which of them; -1 for a space
};

std::vector<Piece> piecesOf(std::u32string_view text, int &letters) {
  std::vector<Piece> pieces;
  letters = 0;
  for (size_t at = 0; at < text.size();) {
    size_t end = at + 1;
    if (phIsSpace(text[at])) {
      pieces.push_back({text.substr(at, 1)});
    } else {
      while (end < text.size() && phIsMark(text[end]))
        ++end;
      pieces.push_back({text.substr(at, end - at), letters++});
    }
    at = end;
  }
  return pieces;
}

} // namespace

struct PhScrambleTextNode::Impl {
  std::string characters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
  float scrambled = 0.3f;
  int changes = 30;
  PhScrambleOrder order = PhScrambleOrder::Forward;
  int seed = 0;

  // When each of them has its turn, from 0 on.
  std::vector<int> turns(int letters) const {
    std::vector<int> turn(letters);
    std::iota(turn.begin(), turn.end(), 0);
    if (order == PhScrambleOrder::Backward)
      std::ranges::reverse(turn);
    if (order == PhScrambleOrder::Random) {
      PhAudioChance chance(static_cast<uint32_t>(seed));
      for (int i = letters - 1; i > 0; --i)
        std::swap(turn[i], turn[chance.of(i + 1)]);
    }
    return turn;
  }
};

PhScrambleTextNode::PhScrambleTextNode() : _impl(std::make_unique<Impl>()) {
  setName("Scramble Text");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("text", "string");
  addInput("progress", "number")->setValue(1.0);
  addOutput("text", "string");
}

PhScrambleTextNode::~PhScrambleTextNode() = default;

const std::string &PhScrambleTextNode::characters() const {
  return _impl->characters;
}
void PhScrambleTextNode::setCharacters(const std::string &characters) {
  if (_impl->characters == characters)
    return;
  _impl->characters = characters;
  notifyPropertyChanged("characters");
}

float PhScrambleTextNode::scrambled() const { return _impl->scrambled; }
void PhScrambleTextNode::setScrambled(float part) {
  part = std::clamp(part, 0.0f, 1.0f);
  if (_impl->scrambled == part)
    return;
  _impl->scrambled = part;
  notifyPropertyChanged("scrambled");
}

int PhScrambleTextNode::changes() const { return _impl->changes; }
void PhScrambleTextNode::setChanges(int count) {
  count = std::max(count, 0);
  if (_impl->changes == count)
    return;
  _impl->changes = count;
  notifyPropertyChanged("changes");
}

PhScrambleOrder PhScrambleTextNode::order() const { return _impl->order; }
void PhScrambleTextNode::setOrder(PhScrambleOrder order) {
  if (_impl->order == order)
    return;
  _impl->order = order;
  notifyPropertyChanged("order");
}

int PhScrambleTextNode::seed() const { return _impl->seed; }
void PhScrambleTextNode::setSeed(int seed) {
  if (_impl->seed == seed)
    return;
  _impl->seed = seed;
  notifyPropertyChanged("seed");
}

void PhScrambleTextNode::process() {
  const std::u32string text =
      phCodePoints(phValueText(findInput("text")->value()));
  const PhVariant &given = findInput("progress")->value();
  double progress = given.isNumeric() ? given.toReal() : 1.0;
  progress = std::isnan(progress) ? 1.0 : std::clamp(progress, 0.0, 1.0);

  int letters = 0;
  const std::vector<Piece> pieces = piecesOf(text, letters);
  if (progress >= 1.0 || letters == 0) {
    findOutput("text")->setValue(PhVariant(phFromCodePoints(text)));
    return;
  }

  std::vector<std::u32string_view> from;
  int own = 0;
  const std::u32string characters = phCodePoints(_impl->characters);
  for (const Piece &piece : piecesOf(characters, own))
    if (piece.letter >= 0)
      from.push_back(piece.text);
  if (from.empty())
    for (const Piece &piece : pieces)
      if (piece.letter >= 0)
        from.push_back(piece.text);

  const std::vector<int> turns = _impl->turns(letters);
  const double change = std::floor(progress * _impl->changes);
  std::u32string made;
  // What is not there yet leaves its place empty, but for the end.
  size_t shown = 0;
  for (const Piece &piece : pieces) {
    if (piece.letter < 0) {
      made += piece.text;
      continue;
    }
    const double itself = (turns[piece.letter] + 1.0) / letters;
    if (progress >= itself) {
      made += piece.text;
    } else if (progress >= itself - _impl->scrambled) {
      PhAudioChance chance(static_cast<uint32_t>(_impl->seed),
                           static_cast<uint64_t>(change) + 1,
                           static_cast<uint64_t>(piece.letter) + 1);
      made += from[chance.of(static_cast<int>(from.size()))];
    } else {
      made += U' ';
      continue;
    }
    shown = made.size();
  }
  made.resize(shown);
  findOutput("text")->setValue(PhVariant(phFromCodePoints(made)));
}

PH_REGISTRATION {
  PhEnum<PhScrambleOrder>("ScrambleOrder")
      .module("Graph")
      .value("Forward", PhScrambleOrder::Forward)
      .value("Backward", PhScrambleOrder::Backward)
      .value("Random", PhScrambleOrder::Random);
  PhType<PhScrambleTextNode>("ScrambleTextNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Text")
      .typeMeta(PhMeta::Label, "Scramble Text")
      .typeMeta(PhMeta::Description,
                "A text that comes out of a jumble: its letters are any others "
                "until each, one after the other, is its own. progress is how "
                "far it is, from 0 to 1: a Tween's value.")
      .property("characters", &PhScrambleTextNode::characters,
                &PhScrambleTextNode::setCharacters)
      .meta(PhMeta::Description,
            "What the other letters are taken from. Empty, from the text "
            "itself: so Japanese stays Japanese, and as wide.")
      .property("scrambled", &PhScrambleTextNode::scrambled,
                &PhScrambleTextNode::setScrambled)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How much of the way a letter is another before it is itself. At "
            "1 all are there from the start, at 0 each appears as if typed.")
      .property("changes", &PhScrambleTextNode::changes,
                &PhScrambleTextNode::setChanges)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How often a letter is changed for another on the whole way.")
      .property("order", &PhScrambleTextNode::order,
                &PhScrambleTextNode::setOrder)
      .property("seed", &PhScrambleTextNode::seed, &PhScrambleTextNode::setSeed)
      .meta(PhMeta::Description, "Another one gives other letters.");
}
