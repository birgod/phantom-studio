#pragma once

#include "core/PhColor.hpp"
#include "core/PhLineEditor.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class PhPanelPainter;
class PhTextSession;
struct PhTextInput;

/**
 * @brief A line of text in a control, while it is typed at an output window
 *
 * What a text field is made of, and a row of a property panel: the line with
 * its caret, the keyboard it is typed on (PhTextSession), and how it is drawn.
 */
class PhTextEntry {
public:
  bool isOpen() const { return _session != nullptr; }
  bool isOf(const std::shared_ptr<PhTextSession> &session) const {
    return _session && _session == session;
  }
  void begin(std::shared_ptr<PhTextSession> session, const std::string &text);
  // The keyboard is given back; the text stays to be read.
  void end();
  // The line is closed, and whoever takes the keyboard has it still.
  std::shared_ptr<PhTextSession> release();

  // As it is seen: what the input method had not settled with it.
  std::string text() const { return _line.shown(); }

  enum class Did { Nothing, Changed, Accepted, Cancelled };
  Did type(const PhTextInput &input);

  // Where the pointer puts the caret, and what it selects. True when it is to
  // be drawn again.
  bool press(int pointer, float x, bool selectAll);
  bool drag(int pointer, float x);
  void letGo(int pointer);

  struct Look {
    PhRectf room; // for the letters
    float height = 0.0f;
    PhColor text;
    PhColor selected;
    PhColor caret;
  };
  // `text` as a line in `look`: where a press finds its letters from then on.
  void place(const PhPanelPainter &painter, const std::string &text,
             const Look &look);
  // The line as it is typed, on a layer of `size`.
  void paint(PhPanelPainter &painter, const PhVector2f &size, const Look &look);

private:
  size_t placeAt(float x) const;

  std::shared_ptr<PhTextSession> _session;
  PhLineEditor _line;
  int _pointer = -1; // that selects
  // Where each place of the line was drawn last, from its start to its end, in
  // the layer's pixels.
  std::vector<float> _places;
  float _shrunk = 1.0f;
};
