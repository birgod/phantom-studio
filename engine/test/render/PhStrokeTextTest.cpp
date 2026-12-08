#include <render/PhPrimitiveBatch.hpp>
#include <render/PhStrokeText.hpp>

#include <string>

#include <gtest/gtest.h>

namespace {

bool draws(std::string_view text) {
  PhPrimitiveBatch batch;
  phAddStrokeText(batch, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
                  {0.0f, 1.0f, 0.0f}, text, 1.0f,
                  PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  return !batch.isEmpty();
}

} // namespace

// Every glyph it says it has draws; capitals as lower case; anything else is
// a gap, and space is one.
TEST(PhStrokeText, DrawsWhatItHasAndLeavesGapsForTheRest) {
  for (const char c :
       std::string("0123456789abcdefghijklmnopqrstuvwxyz#.,:-/_+%()"))
    EXPECT_TRUE(draws(std::string(1, c))) << c;
  EXPECT_TRUE(draws("CAR"));
  EXPECT_FALSE(draws(" "));
  EXPECT_FALSE(draws("?"));
  EXPECT_FALSE(draws(""));
}

TEST(PhStrokeText, IsSixUnitsAGlyph) {
  EXPECT_FLOAT_EQ(phStrokeTextWidth(""), 0.0f);
  EXPECT_FLOAT_EQ(phStrokeTextWidth("a"), 4.0f);
  EXPECT_FLOAT_EQ(phStrokeTextWidth("#3 car"), 34.0f);
}

TEST(PhStrokeText, ALabelHasABackdrop) {
  PhPrimitiveBatch batch;
  phAddStrokeLabel2d(batch, {0.0f, 0.0f}, " ", 12.0f, 0.01f,
                     PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  EXPECT_FALSE(batch.isEmpty());
}
