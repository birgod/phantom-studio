#include <core/PhImage.hpp>
#include <device/sensor/PhTrackedObjects.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/cv/PhObjectsFilterNode.hpp>
#include <graph/nodes/cv/PhTrackObjectsNode.hpp>
#include <resource/cv/PhTrackingZoneResource.hpp>
#include "PhCvBackgroundNode.hpp"
#include "PhCvBlobsNode.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <random>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kWidth = 160;
constexpr int kHeight = 120;

struct Patch {
  int x, y, width, height;
  // What it multiplies the wall by, or with `shade` 0 its own colour.
  float shade = 0.0f;
  int r = 40, g = 60, b = 200;
};

// A coloured wall that a camera's noise is on, with patches before it.
std::shared_ptr<PhImage> wall(std::mt19937 &noise,
                              const std::vector<Patch> &patches = {},
                              PhPixelFormat format = PhPixelFormat::RGB8) {
  std::normal_distribution<float> grain(0.0f, 2.0f);
  const int channels = format == PhPixelFormat::R8 ? 1 : 3;
  auto image = std::make_shared<PhImage>(kWidth, kHeight, format);
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      float colour[3] = {180.0f, 150.0f, 110.0f};
      for (const Patch &p : patches)
        if (x >= p.x && x < p.x + p.width && y >= p.y && y < p.y + p.height) {
          const float own[3] = {static_cast<float>(p.r),
                                static_cast<float>(p.g),
                                static_cast<float>(p.b)};
          for (int c = 0; c < 3; ++c)
            colour[c] = p.shade > 0.0f ? colour[c] * p.shade : own[c];
        }
      uint8_t *pixel =
          image->data() + (static_cast<size_t>(y) * kWidth + x) * channels;
      for (int c = 0; c < channels; ++c)
        pixel[c] = static_cast<uint8_t>(
            std::clamp(colour[c] + grain(noise), 0.0f, 255.0f));
    }
  return image;
}

struct Camera {
  PhCvBackgroundNode node;
  std::mt19937 noise{7};

  std::shared_ptr<PhImage> see(const std::vector<Patch> &patches = {},
                               PhPixelFormat format = PhPixelFormat::RGB8) {
    node.findInput("image")->setValue(PhVariant(wall(noise, patches, format)));
    node.process();
    return node.findOutput("mask")->value().getAs<PhImage>();
  }
  // Nothing is said of it before the first picture.
  bool ready() {
    const PhVariant &value = node.findOutput("ready")->value();
    return value.isBool() && value.toBool();
  }
  void learn(PhPixelFormat format = PhPixelFormat::RGB8) {
    node.setLearnTime(0.0f);
    for (int i = 0; i < 30; ++i)
      see({}, format);
    ASSERT_TRUE(ready());
  }
};

// The share of a part of the mask that is lit.
float lit(const PhImage &mask, int x, int y, int width, int height) {
  int count = 0;
  for (int v = y; v < y + height; ++v)
    for (int u = x; u < x + width; ++u)
      count += mask.data()[static_cast<size_t>(v) * mask.width() + u] == 255;
  return static_cast<float>(count) / static_cast<float>(width * height);
}

} // namespace

TEST(PhCvBackgroundNode, SaysWhatIsNewAndNotTheWall) {
  Camera camera;
  camera.learn();
  auto mask = camera.see();
  ASSERT_TRUE(mask);
  EXPECT_EQ(mask->format(), PhPixelFormat::R8);
  EXPECT_LT(lit(*mask, 0, 0, kWidth, kHeight), 0.002f) << "only noise";

  mask = camera.see({{60, 30, 30, 50}});
  EXPECT_GT(lit(*mask, 62, 32, 26, 46), 0.99f);
  EXPECT_LT(lit(*mask, 0, 0, 55, kHeight), 0.002f);
  EXPECT_LT(lit(*mask, 95, 0, 60, kHeight), 0.002f);

  // It knows the wall behind.
  const auto behind =
      camera.node.findOutput("background")->value().getAs<PhImage>();
  ASSERT_TRUE(behind);
  const uint8_t *p = behind->data() + (55 * kWidth + 75) * 3;
  EXPECT_NEAR(p[0], 180, 6);
  EXPECT_NEAR(p[2], 110, 6);
}

TEST(PhCvBackgroundNode, NothingIsNewWhileItLearns) {
  Camera camera;
  camera.node.setLearnTime(0.15f);
  const auto began = std::chrono::steady_clock::now();
  int pictures = 0;
  do {
    // Someone walks through meanwhile.
    const auto mask = camera.see({{(pictures * 12) % 130, 30, 20, 50}});
    ASSERT_TRUE(mask);
    EXPECT_EQ(lit(*mask, 0, 0, kWidth, kHeight), 0.0f);
    ++pictures;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    ASSERT_LT(std::chrono::steady_clock::now() - began,
              std::chrono::seconds(10));
  } while (!camera.ready()); // nothing is said of it before a picture
  EXPECT_GE(std::chrono::steady_clock::now() - began,
            std::chrono::milliseconds(150));
}

TEST(PhCvBackgroundNode, LearnsAgainWhenTold) {
  Camera camera;
  camera.learn();
  const Patch chair{60, 30, 30, 50};
  EXPECT_GT(lit(*camera.see({chair}), 62, 32, 26, 46), 0.99f);
  camera.node.findInput("learn")->setValue(PhVariant(true));
  camera.see({chair});
  EXPECT_FALSE(camera.ready());
  for (int i = 0; i < 30; ++i)
    camera.see({chair});
  ASSERT_TRUE(camera.ready());
  EXPECT_LT(lit(*camera.see({chair}), 62, 32, 26, 46), 0.01f)
      << "the chair is always there now";
}

TEST(PhCvBackgroundNode, WhatStaysIsAbsorbedOnlyWhenAsked) {
  const Patch chair{60, 30, 30, 50};
  const auto after = [&](float absorbTime) {
    Camera camera;
    camera.node.setAbsorbTime(absorbTime);
    camera.learn();
    const auto until =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(900);
    std::shared_ptr<PhImage> mask;
    while (std::chrono::steady_clock::now() < until) {
      mask = camera.see({chair});
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return lit(*mask, 62, 32, 26, 46);
  };
  EXPECT_LT(after(0.3f), 0.05f);
  EXPECT_GT(after(0.0f), 0.99f) << "never";
  EXPECT_GT(after(60.0f), 0.99f) << "not yet";
}

TEST(PhCvBackgroundNode, AShadowIsNoThingInColour) {
  Camera camera;
  camera.learn();
  const Patch shadow{60, 30, 30, 50, 0.7f};
  EXPECT_LT(lit(*camera.see({shadow}), 62, 32, 26, 46), 0.05f);
  camera.node.setIgnoreShadows(false);
  EXPECT_GT(lit(*camera.see({shadow}), 62, 32, 26, 46), 0.99f);

  // Darker is all a grey picture has of a person.
  Camera infrared;
  infrared.learn(PhPixelFormat::R8);
  EXPECT_GT(lit(*infrared.see({shadow}, PhPixelFormat::R8), 62, 32, 26, 46),
            0.99f);
}

TEST(PhCvBackgroundNode, ASettingShowsOnThePictureThereIs) {
  Camera camera;
  camera.learn();
  const Patch faint{60, 30, 30, 50, 0.0f, 190, 160, 120};
  camera.node.setThreshold(30.0f);
  EXPECT_LT(lit(*camera.see({faint}), 62, 32, 26, 46), 0.05f);
  camera.node.setThreshold(2.0f);
  camera.node.process(); // no new picture
  const auto mask = camera.node.findOutput("mask")->value().getAs<PhImage>();
  ASSERT_TRUE(mask);
  EXPECT_GT(lit(*mask, 62, 32, 26, 46), 0.9f);
}

TEST(PhCvBackgroundNode, StartsOverForAnotherSizeAndTakesNone) {
  Camera camera;
  camera.learn();
  auto small = std::make_shared<PhImage>(80, 60, PhPixelFormat::RGBA8);
  small->fill(10, 20, 30, 255);
  camera.node.findInput("image")->setValue(PhVariant(small));
  camera.node.process();
  EXPECT_FALSE(camera.ready());
  auto mask = camera.node.findOutput("mask")->value().getAs<PhImage>();
  ASSERT_TRUE(mask);
  EXPECT_EQ(mask->width(), 80);

  camera.node.findInput("image")->setValue(PhVariant());
  camera.node.process();
  EXPECT_FALSE(camera.node.findOutput("mask")->value().getAs<PhImage>());
}

// The README's chain: someone who walks into a zone of the picture is in it.
TEST(PhCvBackgroundNode, FollowsSomeoneIntoAZone) {
  Camera camera;
  camera.learn();
  PhCvBlobsNode blobs;
  PhTrackObjectsNode track;
  track.setAppearTime(0.0f);
  PhObjectsFilterNode filter;
  auto zone = std::make_shared<PhTrackingZoneResource>();
  zone->setNumber(3);
  zone->setPosition(PhVector3f(130.0f, 0.0f, 60.0f));
  zone->setSize(PhVector3f(60.0f, 2.5f, 120.0f));
  filter.setZones({zone});

  int id = 0;
  bool wasOutside = false;
  for (int step = 0; step < 25; ++step) {
    const int x = 10 + 4 * step;
    blobs.findInput("image")->setValue(
        PhVariant(camera.see({{x, 30, 30, 50}})));
    blobs.process();
    ASSERT_EQ(blobs.findOutput("count")->value().toReal(), 1.0);
    track.findInput("boxes")->setValue(blobs.findOutput("blobs")->value());
    track.process();
    filter.findInput("frame")->setValue(track.findOutput("frame")->value());
    filter.process();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (step < 2)
      continue;
    const auto frame =
        filter.findOutput("frame")->value().getAs<PhObjectFrame>();
    ASSERT_TRUE(frame);
    if (x + 15 < 90) {
      EXPECT_TRUE(frame->objects.empty()) << "outside, at " << x;
      wasOutside = true;
    } else if (x + 15 > 110) {
      ASSERT_EQ(frame->objects.size(), 1u) << "inside, at " << x;
      EXPECT_EQ(frame->objects[0].zone, 3);
      if (id) {
        EXPECT_EQ(frame->objects[0].id, id);
      }
      id = frame->objects[0].id;
    }
  }
  EXPECT_TRUE(wasOutside);
  EXPECT_NE(id, 0);
}
