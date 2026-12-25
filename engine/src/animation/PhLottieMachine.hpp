#pragma once

#include "core/PhColor.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <variant>
#include <vector>

/**
 * @brief What a .lottie file does when it is pointed at (a state machine)
 *
 * In each of its states something of the file is played. It goes from one to
 * another by what its inputs are at, and those are changed by a pointer, by
 * what was played having come to its end, and by whoever shows it.
 *
 * This is what the file says (dotLottie 2); PhLottieMachineRun does it. Inputs
 * and states are named by where they are in the lists here.
 */
struct PH_API PhLottieMachine {
  // Of an input. None for an event, which is only ever fired.
  using Value = std::variant<std::monostate, double, bool, std::string>;
  struct Input {
    std::string name;
    Value first; // what it begins at
    bool isEvent() const { return first.index() == 0; }
  };
  // A value, or what an input is at then.
  struct Operand {
    Value value;
    int input = -1;
  };

  struct Guard {
    enum class Is : uint8_t {
      Fired,
      Equal,
      NotEqual,
      Greater,
      GreaterOrEqual,
      Less,
      LessOrEqual
    };
    Is is = Is::Fired;
    int input = -1;
    Operand to;
  };
  struct Transition {
    int to = -1;
    std::vector<Guard> guards; // all of them
    // Above 0 it takes that long, eased as PhTween::bezier does.
    double seconds = 0.0;
    PhVector2f leave{0.0f, 0.0f}, arrive{1.0f, 1.0f};
  };
  struct Action {
    enum class Kind : uint8_t {
      Set,
      Add,
      Subtract,
      Toggle,
      Reset,
      Fire,
      SetTheme,
      SetFrame,
      SetProgress, // 0 to 1
      Tell         // whoever shows it
    };
    Kind kind = Kind::Set;
    int input = -1;
    Operand value;
  };

  struct State {
    std::string name;
    // Its transitions count in every other state too, and before theirs. It
    // plays nothing itself.
    bool isGlobal = false;
    std::string clip;   // of the file; empty for the one there is
    std::string marker; // empty for all of it, as one it does not have is
    bool isPlaying = false;
    bool isLooping = false;
    int rounds = 0; // of a loop, 0 for no end
    bool isBackwards = false;
    bool isBouncing = false; // there and back is one round
    double speed = 1.0;      // above 0
    PhColor background{0.0f, 0.0f, 0.0f, 0.0f};
    bool isFinal = false;
    std::vector<Transition> transitions;
    std::vector<Action> onEnter, onLeave;
  };
  struct Interaction {
    enum class When : uint8_t {
      Press,
      Release,
      Click,
      Enter,
      Move,
      Leave,
      End,  // of what `state` plays
      Round // the same, each one of a loop
    };
    When when = When::Press;
    std::string layer; // of the animation; empty for all of it
    int state = -1;
    std::vector<Action> actions;
  };

  std::string id;
  std::string name; // for a person to read
  std::vector<Input> inputs;
  std::vector<State> states;
  int first = -1;
  int global = -1; // the state that is
  std::vector<Interaction> interactions;
  // The names those have, each once.
  std::vector<std::string> layers;
  bool takesPointer = false;
  bool takesHover = false;
  std::string leftOut; // what of it is, as a sentence; mostly nothing

  int input(const std::string &named) const;
  int state(const std::string &named) const;

  // From the .json of one. Null if it has no state to begin in.
  static std::shared_ptr<const PhLottieMachine>
  read(const std::string &id, const std::string &name, const PhArchive &json);
};
