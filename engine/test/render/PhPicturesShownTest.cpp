#include <render/PhPicturesShown.hpp>

#include <gtest/gtest.h>

namespace {

bool isNew(PhPicturesShown &shown, const void *texture, uint64_t picture) {
  const PhPicturesShown::Look look(shown);
  return PhPicturesShown::isNew(texture, picture);
}

} // namespace

TEST(PhPicturesShownTest, APictureIsNewToEachSceneOnce) {
  PhPicturesShown one, other;
  const int texture = 0;
  const uint64_t first = PhPicturesShown::nextPicture();
  EXPECT_TRUE(isNew(one, &texture, first));
  EXPECT_FALSE(isNew(one, &texture, first));
  EXPECT_TRUE(isNew(other, &texture, first));
  EXPECT_TRUE(isNew(one, &texture, PhPicturesShown::nextPicture()));
}

TEST(PhPicturesShownTest, ATextureWithoutAPictureHasNothingNew) {
  PhPicturesShown shown;
  const int texture = 0;
  EXPECT_FALSE(isNew(shown, &texture, 0));
  EXPECT_TRUE(shown.isWatching());
}

// Who is not looking for what to draw is not told that there is nothing new.
TEST(PhPicturesShownTest, EveryPictureIsNewToWhoDoesNotLook) {
  const int texture = 0;
  const uint64_t picture = PhPicturesShown::nextPicture();
  EXPECT_TRUE(PhPicturesShown::isNew(&texture, picture));
  EXPECT_TRUE(PhPicturesShown::isNew(&texture, picture));
}

TEST(PhPicturesShownTest, AScenesOwnPicturesAreFollowedForAWhile) {
  PhPicturesShown shown;
  const int texture = 0;
  const auto roundsUntilRest = [&] {
    int rounds = 0;
    for (; rounds < 20; ++rounds) {
      uint64_t picture = 0;
      {
        const PhPicturesShown::Step step(shown);
        picture = PhPicturesShown::nextPicture();
      }
      if (!isNew(shown, &texture, picture))
        break;
    }
    return rounds;
  };
  const int rounds = roundsUntilRest();
  EXPECT_GT(rounds, 0);
  EXPECT_LT(rounds, 10);
  EXPECT_EQ(roundsUntilRest(), 0);
  // Something in it moved.
  shown.moved();
  EXPECT_EQ(roundsUntilRest(), rounds);
  // Another scene's picture is followed for as long as they come.
  for (int i = 0; i < 20; ++i)
    EXPECT_TRUE(isNew(shown, &texture, PhPicturesShown::nextPicture()));
}
