#pragma once

#include "animation/PhLottieMachine.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

/**
 * @brief Does what a PhLottieMachine says
 *
 * It is told what happens (a pointer, an end, an input set from outside) and
 * tells its stage at once what is to be shown for it. Time is the stage's.
 *
 * One that goes from state to state without an end stops where it is: see
 * problem().
 */
class PH_API PhLottieMachineRun {
public:
  using Machine = PhLottieMachine;
  using Value = Machine::Value;

  // What it plays on. It is told in the middle of things: nothing here may call
  // the run in turn.
  class PH_API Stage {
  public:
    virtual ~Stage();
    // Plays as the state says, from where it begins, or from the moment there
    // is if that is in it.
    virtual void show(const Machine::State &state, bool fromStart) = 0;
    // Goes to where `state` begins as `by` says, after which blended() is to be
    // called. False, with nothing done, if there is no way from here.
    virtual bool blend(const Machine::State &state,
                       const Machine::Transition &by) = 0;
    virtual void setTheme(const std::string &id) = 0;
    virtual void setFrame(double frame) = 0;
    virtual void setProgress(double progress) = 0; // 0 to 1
    virtual void tell(const std::string &event) = 0;
  };

  // Both have to outlast it. Begins at once, with `inputs` in place of what the
  // file has for them.
  PhLottieMachineRun(const Machine &machine, Stage &stage,
                     const std::map<std::string, Value> &inputs = {});

  const Machine::State &state() const {
    return _machine.states[static_cast<size_t>(_state)];
  }
  // Of the name in the file; nothing for an event, or what is no input.
  Value input(const std::string &name) const;
  // False if it has none of that name and kind.
  bool setInput(const std::string &name, const Value &value);
  bool fire(const std::string &event);

  // What the stage played came round so often, and to its end.
  void played(int rounds, bool isOver);
  // The stage is where blend() was to lead.
  void blended();
  bool isBlending() const { return _next >= 0; }

  // One of several pointers, with those of the machine's `layers` that are
  // under it. Null where it is not over the animation at all.
  using Layers = std::set<std::string>;
  void move(int pointer, const Layers *under);
  void press(int pointer, const Layers *under);
  void release(int pointer, const Layers *under);
  void leave(int pointer);

  // Why it stopped for good; mostly nothing.
  const std::string &problem() const { return _problem; }

private:
  using When = Machine::Interaction::When;
  struct Pointer {
    std::optional<Layers> under, pressed;
    bool isHovering = false; // a mouse, there also unpressed
  };

  const Value &valueOf(const Machine::Operand &operand) const;
  bool holds(const Machine::Guard &guard) const;
  const Machine::Transition *wayFrom(int state);
  // Goes on for as long as there is somewhere to go.
  void settle();
  void go(const Machine::Transition &by);
  void enter(int state, bool fromStart);
  void act(const Machine::Action &action);
  void act(const std::vector<Machine::Action> &actions);
  void interact(When when, const Layers *under, const Layers *except = nullptr);
  void cross(Pointer &pointer, const Layers *under);
  // Counts what it does for one thing it was told.
  void begin() { _spent = 0; }
  bool spend(size_t steps = 1);

  const Machine &_machine;
  Stage &_stage;
  std::vector<Value> _inputs;
  int _state = 0;
  int _next = -1;  // while blending
  int _fired = -1; // the last event, until it has been looked at
  std::map<int, Pointer> _pointers;
  size_t _spent = 0;
  std::string _problem;
};
