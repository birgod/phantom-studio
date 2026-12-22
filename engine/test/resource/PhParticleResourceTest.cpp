#include <core/PhGradient.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhVariant.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <memory>

#include <gtest/gtest.h>

TEST(PhGradientTest, BlendsBetweenItsStopsAndHoldsBeyondThem) {
  const PhGradient gradient({{0.75f, PhColor(1.0f, 0.0f, 0.0f, 0.0f)},
                             {0.25f, PhColor(0.0f, 0.0f, 1.0f, 1.0f)}});
  EXPECT_EQ(gradient.color(0.0f), PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  EXPECT_EQ(gradient.color(1.0f), PhColor(1.0f, 0.0f, 0.0f, 0.0f));
  const PhColor middle = gradient.color(0.5f);
  EXPECT_NEAR(middle.r, 0.5f, 1e-5f);
  EXPECT_NEAR(middle.b, 0.5f, 1e-5f);
  EXPECT_NEAR(middle.a, 0.5f, 1e-5f);
}

TEST(PhGradientTest, TwoStopsAtOnePlaceAreAnEdge) {
  const PhGradient gradient({{0.0f, PhColor(0.0f, 0.0f, 0.0f, 1.0f)},
                             {0.5f, PhColor(0.0f, 0.0f, 0.0f, 1.0f)},
                             {0.5f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)},
                             {1.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)}});
  EXPECT_NEAR(gradient.color(0.499f).r, 0.0f, 1e-5f);
  EXPECT_NEAR(gradient.color(0.5f).r, 1.0f, 1e-5f);
}

TEST(PhGradientTest, WithoutStopsIsWhite) {
  EXPECT_EQ(PhGradient().color(0.5f), PhColor(1.0f, 1.0f, 1.0f, 1.0f));
}

TEST(PhParticleResourceTest, AnEditIsANewSettingsWhole) {
  PhParticleResource particles;
  const auto before = particles.settings();
  PhTypeInfo *type = particles.typeInfo();
  ASSERT_NE(type, nullptr);
  ASSERT_TRUE(type->setPropertyValue(&particles, "rate", PhVariant(1234.0f)));
  EXPECT_NE(particles.settings(), before);
  EXPECT_EQ(particles.settings()->rate, 1234.0f);
  // Whoever took it still reads what it was.
  EXPECT_EQ(before->rate, PhParticleSettings().rate);
}

TEST(PhParticleResourceTest, IsSavedAndReadBack) {
  PhParticleResource particles;
  PhParticleSettings settings;
  settings.rate = 77.0f;
  settings.shape = PhParticleShape::Circle;
  settings.speed = PhVector2f(3.0f, 4.5f);
  settings.blend = PhParticleBlend::Alpha;
  settings.colorOverLife =
      PhGradient({{0.0f, PhColor(1.0f, 0.5f, 0.0f, 1.0f)},
                  {0.3f, PhColor(0.0f, 0.5f, 1.0f, 0.25f)}});
  settings.sizeOverLife.insertKey({0.0, 0.0, PhKeyInterp::Linear});
  settings.sizeOverLife.insertKey({1.0, 2.0, PhKeyInterp::Linear});
  particles.setSettings(settings);

  const PhArchive node =
      PhReflectionArchive::save(&particles, particles.typeInfo());
  PhParticleResource read;
  PhReflectionArchive::load(&read, read.typeInfo(), node);
  const auto got = read.settings();
  EXPECT_EQ(got->rate, 77.0f);
  EXPECT_EQ(got->shape, PhParticleShape::Circle);
  EXPECT_EQ(got->speed.y(), 4.5f);
  EXPECT_EQ(got->blend, PhParticleBlend::Alpha);
  EXPECT_EQ(got->colorOverLife, settings.colorOverLife);
  ASSERT_EQ(got->sizeOverLife.keyCount(), 2u);
  EXPECT_NEAR(got->sizeOverLife.evaluate(0.5), 1.0, 1e-9);
}
