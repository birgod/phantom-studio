#pragma once

#include <graph/nodes/device/PhSensorNode.hpp>
#include "PhStreamDeck.hpp"
#include "PhStreamDeckResource.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <vector>

// What the nodes of a deck share: only what is done to it after they started
// counts, so a key pressed before a show does not start its first cue.
class PhStreamDeckNode : public PhSensorNode {
public:
  PhStreamDeckNode();

  void onStart() override;
  void onStop() override;

protected:
  // What came since the last step, oldest first.
  std::vector<PhStreamDeckEvent> take();
  std::shared_ptr<PhStreamDeckResource> deck() const;

  // The inputs "text", "color" and "image", which put something there while
  // the node plays; what is not wired stays as the asset has it.
  void addDisplayInputs();
  void showInputs(PhStreamDeckPlace place, int number);

private:
  int64_t _startNs = 0;
  // Where something of this node's is.
  std::weak_ptr<PhStreamDeckResource> _shownOn;
  PhStreamDeckPlace _shownPlace = PhStreamDeckPlace::Key;
  int _shownNumber = 0;
  PhStreamDeckShown _shown;
};

// A key: "pressed" and "released" fire on the steps it was, both when it was
// tapped between two; "held" is whether it is down.
//
// With `key` at 0 it is any key, and "number" says which: one press or release
// a step, in order. It then shows nothing.
class PhStreamDeckKeyNode : public PhStreamDeckNode {
public:
  PhStreamDeckKeyNode();

  int key() const { return _key; }
  void setKey(int key);
  // Takes on the next key that is pressed, and is off again.
  bool learn() const { return _learn; }
  void setLearn(bool learn);

  void onStart() override;
  void process() override;

private:
  int _key = 1;
  bool _learn = false;
  std::deque<PhStreamDeckEvent> _waiting;
  int _number = 0;
  bool _held = false;
};

// A dial, which turns without end: "value" goes from `minimum` to `maximum` by
// `step` a click and stops there. "steps" is how many clicks it was turned this
// step, clockwise above 0. What comes in at "set" is where it goes on from: the
// variable it sets, when something else sets that too.
class PhStreamDeckDialNode : public PhStreamDeckNode {
public:
  PhStreamDeckDialNode();

  int dial() const { return _dial; }
  void setDial(int dial);
  double minimum() const { return _minimum; }
  void setMinimum(double minimum);
  double maximum() const { return _maximum; }
  void setMaximum(double maximum);
  double step() const { return _step; }
  void setStep(double step);
  double initial() const { return _initial; }
  void setInitial(double initial);

  void onStart() override;
  void process() override;

private:
  int _dial = 1;
  double _minimum = 0.0;
  double _maximum = 1.0;
  double _step = 0.02;
  double _initial = 0.0;
  double _value = 0.0;
  bool _held = false;
  std::optional<double> _set;
};

// The strip: what is on it, all of it (`part` 0) or above one dial, and where
// it is touched there: "x" and "y" from 0 to 1, from the left and the top.
// "swipe" is how far across, right above 0.
class PhStreamDeckStripNode : public PhStreamDeckNode {
public:
  PhStreamDeckStripNode();

  int part() const { return _part; }
  void setPart(int part);

  void process() override;

private:
  int _part = 0;
};
