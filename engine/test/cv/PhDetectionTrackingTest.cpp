#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhString.hpp>
#include <core/PhTensor.hpp>
#include <cv/PhDetectionTracking.hpp>
#include <cv/PhLineCounting.hpp>
#include <cv/PhObjectDetection.hpp>
#include <media/PhMediaDecoder.hpp>
#include <ml/PhMlBackend.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/cv/PhCountCrossingsNode.hpp>
#include <scene/graph/nodes/cv/PhTrackDetectionsNode.hpp>
#include <serialization/PhArchive.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <vector>

#include <gtest/gtest.h>

// Things moving through pictures, made up by the test so where each really is
// is known: the trackers have to keep one id on each.
namespace {

constexpr float kFrame = 1.0f / 30.0f;
constexpr int kCar = 2, kTruck = 7, kBoat = 8;

const PhDetectionTrackerMethod kMethods[] = {
    PhDetectionTrackerMethod::ByteTrack, PhDetectionTrackerMethod::OcSort,
    PhDetectionTrackerMethod::BotSort};

const char *nameOf(PhDetectionTrackerMethod m) {
  switch (m) {
  case PhDetectionTrackerMethod::ByteTrack:
    return "ByteTrack";
  case PhDetectionTrackerMethod::OcSort:
    return "OC-SORT";
  case PhDetectionTrackerMethod::BotSort:
    return "BoT-SORT";
  }
  return "?";
}

PhDetection box(float cx, float cy, float w, float h, float score = 0.9f,
                int label = kCar) {
  return {cx - 0.5f * w, cy - 0.5f * h, w, h, label, score};
}

PhDetectionTrackerOptions optionsFor(PhDetectionTrackerMethod method) {
  PhDetectionTrackerOptions o;
  o.method = method;
  return o;
}

// The track whose detection this step was `index`; null when none took it.
const PhTrackedDetection *takerOf(const std::vector<PhTrackedDetection> &tracks,
                                  int index) {
  for (const PhTrackedDetection &t : tracks)
    if (t.seen && t.detection == index)
      return &t;
  return nullptr;
}

} // namespace

// Two cars passing each other on neighbouring lanes, overlapping as they
// pass: each keeps its id all the way.
TEST(PhDetectionTracker, EachKeepsItsIdAsTwoPass) {
  for (const auto method : kMethods) {
    PhDetectionTracker tracker(optionsFor(method));
    std::map<int, int> idOf; // detection index (which car) -> id
    for (int step = 0; step < 60; ++step) {
      const float a = 50.0f + 10.0f * step, b = 650.0f - 10.0f * step;
      const std::vector<PhDetection> found{box(a, 200.0f, 80.0f, 50.0f),
                                           box(b, 230.0f, 80.0f, 50.0f)};
      const auto &tracks = tracker.update(found, kFrame);
      for (int i = 0; i < 2; ++i) {
        const PhTrackedDetection *t = takerOf(tracks, i);
        ASSERT_NE(t, nullptr) << nameOf(method) << " step " << step;
        if (!idOf.contains(i))
          idOf[i] = t->id;
        EXPECT_EQ(t->id, idOf[i]) << nameOf(method) << " step " << step;
      }
    }
    EXPECT_NE(idOf[0], idOf[1]);
  }
}

// Each says how fast it goes, in pixels a second.
TEST(PhDetectionTracker, SaysHowFastEachGoes) {
  for (const auto method : kMethods) {
    PhDetectionTracker tracker(optionsFor(method));
    std::vector<PhTrackedDetection> last;
    for (int step = 0; step < 40; ++step) {
      const std::vector<PhDetection> found{
          box(100.0f + 6.0f * step, 300.0f - 3.0f * step, 90.0f, 60.0f)};
      last = tracker.update(found, kFrame);
    }
    ASSERT_EQ(last.size(), 1u);
    EXPECT_NEAR(last[0].velocity.x(), 180.0f, 20.0f) << nameOf(method);
    EXPECT_NEAR(last[0].velocity.y(), -90.0f, 20.0f) << nameOf(method);
    EXPECT_NEAR(last[0].x + 0.5f * last[0].width, 100.0f + 6.0f * 39, 3.0f)
        << nameOf(method);
  }
}

// A car going far off is found less and less surely: the unsure detections
// carry its track on. Without them it is lost and comes back as another.
TEST(PhDetectionTracker, TheUnsureCarryATrackOn) {
  for (const auto method : kMethods) {
    for (const bool useLow : {true, false}) {
      PhDetectionTrackerOptions o = optionsFor(method);
      o.useLowScores = useLow;
      o.lostTime = 0.1f;
      PhDetectionTracker tracker(o);
      std::set<int> ids;
      for (int step = 0; step < 50; ++step) {
        // Sure, then unsure for 20 steps, then sure again.
        const float score = step >= 15 && step < 35 ? 0.3f : 0.9f;
        const std::vector<PhDetection> found{box(300.0f, 400.0f - 4.0f * step,
                                                 100.0f - step,
                                                 70.0f - 0.7f * step, score)};
        for (const auto &t : tracker.update(found, kFrame))
          if (t.seen)
            ids.insert(t.id);
      }
      if (useLow)
        EXPECT_EQ(ids.size(), 1u) << nameOf(method);
      else
        EXPECT_EQ(ids.size(), 2u) << nameOf(method);
    }
  }
}

// A car hidden for half a second behind a post: found again where it went,
// under the id it had.
TEST(PhDetectionTracker, FindsOneAgainAfterItWasHidden) {
  for (const auto method : kMethods) {
    PhDetectionTracker tracker(optionsFor(method));
    int id = 0;
    for (int step = 0; step < 50; ++step) {
      std::vector<PhDetection> found;
      if (step < 20 || step >= 35)
        found.push_back(box(100.0f + 8.0f * step, 250.0f, 120.0f, 80.0f));
      const auto &tracks = tracker.update(found, kFrame);
      if (step == 19) {
        ASSERT_EQ(tracks.size(), 1u);
        id = tracks[0].id;
      }
      if (step >= 20 && step < 35) {
        // Expected, not seen.
        ASSERT_EQ(tracks.size(), 1u) << nameOf(method) << " step " << step;
        EXPECT_FALSE(tracks[0].seen);
      }
      if (step >= 35) {
        const PhTrackedDetection *t = takerOf(tracks, 0);
        ASSERT_NE(t, nullptr) << nameOf(method) << " step " << step;
        EXPECT_EQ(t->id, id) << nameOf(method) << " step " << step;
      }
    }
  }
}

// OC-SORT's re-update: after the gap the filter has been run over the way it
// really went, so it no longer believes the speed it had before, and it is
// where it is found from then on.
TEST(PhDetectionTracker, OcSortRunsTheFilterOverTheGap) {
  PhDetectionTracker tracker(optionsFor(PhDetectionTrackerMethod::OcSort));
  std::vector<PhTrackedDetection> tracks;
  for (int step = 0; step < 40; ++step) {
    std::vector<PhDetection> found;
    // It slows down while hidden: 10 pixels a step before, 4 during and
    // after.
    const float x =
        step < 15 ? 100.0f + 10.0f * step : 240.0f + 4.0f * (step - 14);
    if (step < 15 || step >= 25)
      found.push_back(box(x, 250.0f, 140.0f, 90.0f));
    tracks = tracker.update(found, kFrame);
    if (step == 26) {
      ASSERT_EQ(tracks.size(), 1u);
      ASSERT_TRUE(tracks[0].seen);
      // 10 pixels a step before (300 a second), 4 since (120).
      EXPECT_GT(tracks[0].velocity.x(), 60.0f);
      EXPECT_LT(tracks[0].velocity.x(), 200.0f);
    }
  }
  // Ten steps on at the new speed, it has followed it.
  ASSERT_EQ(tracks.size(), 1u);
  EXPECT_NEAR(tracks[0].velocity.x(), 120.0f, 30.0f);
  EXPECT_NEAR(tracks[0].x + 0.5f * tracks[0].width, 240.0f + 4.0f * 25, 1.0f);
}

// The class it was most found as: a van taken for a truck now and then stays
// a car.
TEST(PhDetectionTracker, ItsClassIsTheOneMostFound) {
  for (const auto method : kMethods) {
    PhDetectionTracker tracker(optionsFor(method));
    std::vector<PhTrackedDetection> tracks;
    for (int step = 0; step < 30; ++step) {
      const int label = step % 5 == 2 ? kTruck : kCar;
      const std::vector<PhDetection> found{
          box(200.0f + 3.0f * step, 200.0f, 120.0f, 90.0f, 0.8f, label)};
      tracks = tracker.update(found, kFrame);
      if (!tracks.empty())
        EXPECT_EQ(tracks[0].label, kCar) << nameOf(method) << " step " << step;
    }
    ASSERT_EQ(tracks.size(), 1u);
    EXPECT_NEAR(tracks[0].labelShare, 24.0f / 30.0f, 1e-3f) << nameOf(method);
  }
}

// One picture's mistake does not start a track; something found twice in a
// row does. The first picture's are counted at once.
TEST(PhDetectionTracker, OneFlashIsNotATrack) {
  for (const auto method : kMethods) {
    PhDetectionTracker tracker(optionsFor(method));
    EXPECT_EQ(tracker.update({}, kFrame).size(), 0u);
    const std::vector<PhDetection> flash{box(300, 300, 50, 50)};
    EXPECT_EQ(tracker.update(flash, kFrame).size(), 0u) << nameOf(method);
    EXPECT_EQ(tracker.update({}, kFrame).size(), 0u) << nameOf(method);
    EXPECT_EQ(tracker.update({}, kFrame).size(), 0u) << nameOf(method);
    const std::vector<PhDetection> there{box(100, 100, 50, 50)};
    EXPECT_EQ(tracker.update(there, kFrame).size(), 0u) << nameOf(method);
    const auto &tracks = tracker.update(there, kFrame);
    ASSERT_EQ(tracks.size(), 1u) << nameOf(method);
    EXPECT_EQ(tracks[0].id, 1) << nameOf(method);

    PhDetectionTracker fresh(optionsFor(method));
    EXPECT_EQ(fresh.update(there, kFrame).size(), 1u) << nameOf(method);
  }
}

// A trailer behind a car, now and then taken for a boat: the boat flashes
// make no track of their own, and the car's stays a car.
TEST(PhDetectionTracker, ATrailersFlashesStayOutOfTheCar) {
  PhDetectionTracker tracker;
  std::set<int> ids;
  for (int step = 0; step < 40; ++step) {
    const float x = 150.0f + 6.0f * step;
    std::vector<PhDetection> found{box(x, 200.0f, 120.0f, 80.0f, 0.9f, kCar)};
    if (step % 7 == 3)
      found.push_back(box(x + 110.0f, 215.0f, 100.0f, 50.0f, 0.55f, kBoat));
    for (const auto &t : tracker.update(found, kFrame)) {
      ids.insert(t.id);
      EXPECT_EQ(t.label, kCar);
    }
  }
  EXPECT_EQ(ids.size(), 1u);
}

// BoT-SORT with appearance: two cars of different looks crossing on one lane
// -- their boxes overlapping almost wholly -- each keeps its id.
TEST(PhDetectionTracker, BotSortTellsThemApartByHowTheyLook) {
  PhDetectionTrackerOptions o = optionsFor(PhDetectionTrackerMethod::BotSort);
  PhDetectionTracker tracker(o);
  const std::vector<float> red{1.0f, 0.1f, 0.0f, 0.0f};
  const std::vector<float> blue{0.0f, 0.1f, 1.0f, 0.0f};
  std::map<int, int> idOf;
  for (int step = 0; step < 50; ++step) {
    // They meet in the middle at step 25, then go on.
    const float a = 100.0f + 8.0f * step, b = 500.0f - 8.0f * step;
    const std::vector<PhDetection> found{box(a, 200.0f, 100.0f, 70.0f),
                                         box(b, 204.0f, 100.0f, 70.0f)};
    const std::vector<std::vector<float>> looks{red, blue};
    const auto &tracks = tracker.update(found, kFrame, looks);
    for (int i = 0; i < 2; ++i) {
      const PhTrackedDetection *t = takerOf(tracks, i);
      if (!t)
        continue;
      if (!idOf.contains(i))
        idOf[i] = t->id;
      // Near the middle they are one box: it does not matter which takes
      // which while they cannot be told apart by place, but after they part
      // each has to be its own again.
      if (std::abs(a - b) > 120.0f)
        EXPECT_EQ(t->id, idOf[i]) << "step " << step;
    }
  }
}

// ── Line counting ──────────────────────────────────────────────────────────

namespace {

PhTrackedDetection trackAt(int id, float bottom, int label, int hits = 10,
                           float x = 200.0f) {
  PhTrackedDetection t;
  t.id = id;
  t.x = x;
  t.y = bottom - 80.0f;
  t.width = 120.0f;
  t.height = 80.0f;
  t.score = 0.8f;
  t.label = label;
  t.foundAs = label;
  t.seen = true;
  t.hits = hits;
  return t;
}

} // namespace

TEST(PhLineCounter, ReadsClassGroups) {
  const auto groups = phClassGroups(" Car/truck /bus, motorcycle,, ");
  ASSERT_EQ(groups.size(), 2u);
  EXPECT_EQ(groups[0], (std::vector<std::string>{"car", "truck", "bus"}));
  EXPECT_EQ(groups[1], (std::vector<std::string>{"motorcycle"}));
  EXPECT_TRUE(phClassGroups("").empty());
}

// Each crossing is said once, the way it went; one of a class not counted is
// said as not counting, and only tallied; a track too new, or one passing
// beyond the line's end, is not said at all.
TEST(PhLineCounter, SaysEachCrossingAndWhetherItCounts) {
  constexpr int kBicycle = 1;
  PhLineCounterOptions options;
  options.start = PhVector2f(0.0f, 240.0f);
  options.end = PhVector2f(640.0f, 240.0f);
  PhLineCounter counter(options);
  std::vector<PhLineCrossing> said;
  for (int step = 0; step < 40; ++step) {
    const float down = 200.0f + 4.0f * step, up = 280.0f - 4.0f * step;
    const std::vector<PhTrackedDetection> tracks{
        trackAt(1, down, kCar), trackAt(2, up, kTruck),
        trackAt(3, down, kBicycle), trackAt(4, down, kCar, /*hits=*/2),
        trackAt(5, down, kCar, 10, /*x=*/700.0f)};
    for (const PhLineCrossing &c : counter.update(tracks))
      said.push_back(c);
  }
  ASSERT_EQ(said.size(), 3u);
  const auto of = [&](int id) {
    return *std::ranges::find(said, id, &PhLineCrossing::id);
  };
  EXPECT_TRUE(of(1).forward);
  EXPECT_TRUE(of(1).counts);
  EXPECT_EQ(of(1).label, kCar);
  EXPECT_FALSE(of(2).forward);
  EXPECT_EQ(of(2).label, kTruck);
  EXPECT_FALSE(of(3).counts);
  EXPECT_EQ(counter.forwardCount(), 1);
  EXPECT_EQ(counter.backwardCount(), 1);
  EXPECT_EQ(counter.tally().at(kBicycle).first, 1);

  counter.resetCounts();
  EXPECT_EQ(counter.forwardCount(), 0);
  EXPECT_TRUE(counter.tally().empty());
}

// ── Nodes ──────────────────────────────────────────────────────────────────

namespace {

std::shared_ptr<PhTensor> rows(const std::vector<PhDetection> &found) {
  std::vector<float> values;
  for (const PhDetection &d : found)
    values.insert(values.end(), {d.x, d.y, d.width, d.height, d.score,
                                 static_cast<float>(d.label)});
  return found.empty()
             ? nullptr
             : PhTensor::fromFloats({static_cast<int64_t>(found.size()), 6},
                                    values.data());
}

void pulse(PhGraphNode &node, const char *name) {
  node.findInput(name)->receivePulse(PhVariant(true));
}

// A detector's rows into Track Detections, its tracks into Count Crossings,
// as a graph wired done -> step -> stepped -> step runs them.
struct Gate {
  PhTrackDetectionsNode track;
  PhCountCrossingsNode count;
  int forwardPulses = 0, backwardPulses = 0;
  uint64_t seenForward = 0, seenBackward = 0;
  std::vector<std::string> events;

  Gate() {
    track.setFixedStep(kFrame);
    // A line across the picture at y = 240; forward is downwards.
    count.setLineStart(PhVector2f(0.0f, 240.0f));
    count.setLineEnd(PhVector2f(640.0f, 240.0f));
    count.setClasses("car/truck/bus, motorcycle");
    seenForward = count.findOutput("forward")->revision();
    seenBackward = count.findOutput("backward")->revision();
  }

  void step(const std::vector<PhDetection> &found) {
    const auto r = rows(found);
    track.findInput("detections")->setValue(r ? PhVariant(r) : PhVariant());
    pulse(track, "step");
    track.process();
    const auto tracks = track.findOutput("tracks")->value();
    count.findInput("tracks")->setValue(tracks);
    pulse(count, "step");
    count.process();
    if (const auto f = count.findOutput("forward")->revision();
        f != seenForward) {
      seenForward = f;
      ++forwardPulses;
      events.push_back(count.findOutput("event")->value().toString() + " " +
                       count.findOutput("label")->value().toString());
    }
    if (const auto b = count.findOutput("backward")->revision();
        b != seenBackward) {
      seenBackward = b;
      ++backwardPulses;
      events.push_back(count.findOutput("event")->value().toString() + " " +
                       count.findOutput("label")->value().toString());
    }
  }
};

} // namespace

// A car coming down through the gate is one in; one going up, one out; the
// way each went, whatever the tracker.
TEST(PhCountCrossingsNode, CountsEachWayOnce) {
  for (const auto method : kMethods) {
    Gate gate;
    gate.track.setMethod(method);
    for (int step = 0; step < 60; ++step) {
      std::vector<PhDetection> found{
          box(200.0f, 100.0f + 6.0f * step, 120.0f, 80.0f),
          box(450.0f, 420.0f - 6.0f * step, 120.0f, 80.0f, 0.9f, kTruck)};
      gate.step(found);
    }
    EXPECT_EQ(gate.count.forwardCount(), 1) << nameOf(method);
    EXPECT_EQ(gate.count.backwardCount(), 1) << nameOf(method);
    EXPECT_EQ(gate.forwardPulses, 1) << nameOf(method);
    EXPECT_EQ(gate.backwardPulses, 1) << nameOf(method);
    ASSERT_EQ(gate.events.size(), 2u);
    EXPECT_NE(std::ranges::find(gate.events, "enter car"), gate.events.end());
    EXPECT_NE(std::ranges::find(gate.events, "exit truck"), gate.events.end());
  }
}

// A car parked on the line, its box shaking a few pixels: never counted.
TEST(PhCountCrossingsNode, ACarStandingOnTheLineDoesNotCount) {
  Gate gate;
  for (int step = 0; step < 200; ++step) {
    // Its bottom edge at 240 give or take 6 pixels.
    const float shake = 6.0f * std::sin(0.9f * step);
    gate.step({box(300.0f, 200.0f + shake, 120.0f, 80.0f)});
  }
  EXPECT_EQ(gate.count.forwardCount(), 0);
  EXPECT_EQ(gate.count.backwardCount(), 0);
}

// Only the classes listed count; the rest are in the summary all the same.
// And bicycles riding past the line's end are not through the gate at all.
TEST(PhCountCrossingsNode, CountsOnlyTheClassesListedBetweenItsEnds) {
  Gate gate;
  gate.count.setLineEnd(PhVector2f(400.0f, 240.0f));
  constexpr int kBicycle = 1;
  for (int step = 0; step < 60; ++step)
    gate.step({box(200.0f, 100.0f + 6.0f * step, 60.0f, 60.0f, 0.9f, kBicycle),
               box(550.0f, 100.0f + 6.0f * step, 120.0f, 80.0f)});
  EXPECT_EQ(gate.count.forwardCount(), 0);
  const auto tally = gate.count.tally();
  ASSERT_TRUE(tally.contains(kBicycle));
  EXPECT_EQ(tally.at(kBicycle).first, 1);
  EXPECT_FALSE(tally.contains(kCar));
  EXPECT_NE(gate.count.findOutput("summary")->value().toString().find(
                "bicycle enter 1"),
            std::string::npos);
}

// A trailer found now as a car, now as a boat or a plane is not a car for
// having been a car a little more often than either; a van found as a car, a
// truck and a bus by turns is one vehicle on four wheels all the same, and
// counts as the one it was found as most.
TEST(PhCountCrossingsNode, CountsWhatWasMostlyAVehicleAsTheVehicleItMostlyWas) {
  constexpr int kAirplane = 4, kBus = 5;
  Gate gate;
  for (int step = 0; step < 60; ++step) {
    const int trailer[] = {kCar,      kCar,      kCar,  kBoat, kBoat,
                           kAirplane, kAirplane, kBoat, kCar,  kAirplane};
    const int van[] = {kCar, kTruck, kBus, kCar, kTruck, kCar, kBus};
    gate.step({box(150.0f, 100.0f + 6.0f * step, 100.0f, 50.0f, 0.7f,
                   trailer[step % 10]),
               box(450.0f, 100.0f + 6.0f * step, 120.0f, 80.0f, 0.7f,
                   van[step % 7])});
  }
  EXPECT_EQ(gate.count.forwardCount(), 1);
  ASSERT_EQ(gate.events.size(), 1u);
  EXPECT_EQ(gate.events[0], "enter car");
  const auto tally = gate.count.tally();
  // The trailer is in the summary as what it was found as most.
  EXPECT_TRUE(tally.contains(kBoat) || tally.contains(kAirplane));
}

// Reset starts the counts over.
TEST(PhCountCrossingsNode, ResetStartsTheCountsOver) {
  Gate gate;
  for (int step = 0; step < 60; ++step)
    gate.step({box(200.0f, 100.0f + 6.0f * step, 120.0f, 80.0f)});
  EXPECT_EQ(gate.count.forwardCount(), 1);
  pulse(gate.count, "reset");
  gate.count.process();
  EXPECT_EQ(gate.count.forwardCount(), 0);
  EXPECT_DOUBLE_EQ(gate.count.findOutput("net")->value().toReal(), 0.0);
}

// Track Detections draws what it follows, and says who came and went.
TEST(PhTrackDetectionsNode, DrawsItsTracksAndSaysWhoCameAndWent) {
  PhTrackDetectionsNode node;
  node.setFixedStep(kFrame);
  node.setLostTime(0.1f);
  auto picture = std::make_shared<PhImage>(320, 240, PhPixelFormat::RGBA8);
  node.findInput("image")->setValue(PhVariant(picture));
  const auto appeared = node.findOutput("appeared")->revision();
  for (int i = 0; i < 3; ++i) {
    node.findInput("detections")
        ->setValue(PhVariant(rows({box(100, 100, 60, 40)})));
    pulse(node, "step");
    node.process();
  }
  EXPECT_NE(node.findOutput("appeared")->revision(), appeared);
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 1.0);
  const auto shown = node.findOutput("image")->value().getAs<PhImage>();
  ASSERT_TRUE(shown);
  EXPECT_EQ(shown->width(), 320);
  const auto tracks = node.findOutput("tracks")->value().getAs<PhTensor>();
  ASSERT_TRUE(tracks);
  EXPECT_EQ(tracks->dim(1), 13);

  const auto disappeared = node.findOutput("disappeared")->revision();
  for (int i = 0; i < 10; ++i) {
    node.findInput("detections")->setValue(PhVariant());
    pulse(node, "step");
    node.process();
  }
  EXPECT_NE(node.findOutput("disappeared")->revision(), disappeared);
  EXPECT_DOUBLE_EQ(node.findOutput("count")->value().toReal(), 0.0);
}

// ── A gate's clips ─────────────────────────────────────────────────────────
// The whole chain on recorded video -- the detector, each tracker, the line --
// against what was counted by eye. PHANTOM_GATE_CLIPS names a JSON file:
//
//   { "model": "yolox_s.onnx", "minScore": 0.1, "overlap": 0.45,
//     "classes": "car, motorcycle, truck, bus, bicycle, boat, airplane",
//     "count": "car/truck/bus, motorcycle",
//     "line": [x0, y0, x1, y1], "anchor": 1.0, "margin": 0.015, "every": 1,
//     "clips": [{"file": "coms_in.m4v", "forward": [1, 1],
//                "backward": [0, 0]}] }
//
// The line and the margin are fractions of the picture (its width across,
// its height down; the margin of its height), so clips recorded at other
// sizes of one view share them. forward / backward are the fewest and most
// crossings that are right (a car still on its way when the clip ends may or
// may not be over the line).
// Optional: "model2", a second detector merged with the first; "inputSize"
// and "imageNet" for a DETR (PhObjectDetector's free input size and values);
// "resize" ("native", "letterbox", "stretch"); "merge" ("nms", "soft", "wbf")
// and "softSigma"; "flip"; "focus" [x0, y0, x1, y1] as fractions and
// "focusOnly" (PhDetectionPlan); "options" for the backend
// ({"intraOpThreads": "1"}); "stride" to track every stride-th of the
// pictures detected; and "cache", a folder keeping what was detected for the
// next run.
// Relative paths are from the JSON's folder. PHANTOM_GATE_LOG, a folder, gets
// each clip's tracks as CSV, a file for each method.
TEST(PhGateClips, CountWhatWasCountedByEye) {
  const char *manifest = std::getenv("PHANTOM_GATE_CLIPS");
  if (!manifest || !*manifest)
    GTEST_SKIP() << "PHANTOM_GATE_CLIPS is not set";
  const std::filesystem::path base =
      std::filesystem::path(manifest).parent_path();
  // A URL (a camera's rtsp://) as it is; a relative path from the manifest's
  // folder.
  const auto resolve = [&](const std::string &p) {
    const std::filesystem::path q(p);
    return q.is_absolute() || p.find("://") != std::string::npos ? q : base / q;
  };
  const char *logDir = std::getenv("PHANTOM_GATE_LOG");
  const auto j = PhArchive::fromJson(std::string(
      std::istreambuf_iterator<char>(std::ifstream(manifest).rdbuf()), {}));

  ASSERT_TRUE(PhEngine::getInstance().initialize());
  // How the pictures are looked at, as the manifest says.
  PhDetectionPlan plan;
  plan.minScore = j.value("minScore", 0.1f);
  plan.overlap = j.value("overlap", 0.45f);
  for (const auto part : PhString::split(j.value("classes", ""), ','))
    if (const auto name = PhString::trim(part); !name.empty())
      plan.classes.push_back(PhString::toLower(name));
  const std::string resize = j.value("resize", "native");
  const PhDetectorResize resizeMode =
      resize == "letterbox" ? PhDetectorResize::Letterbox
      : resize == "stretch" ? PhDetectorResize::Stretch
                            : PhDetectorResize::Native;
  const std::string merge = j.value("merge", "nms");
  plan.merge = merge == "soft"  ? PhDetectionMerge::SoftNms
               : merge == "wbf" ? PhDetectionMerge::Wbf
                                : PhDetectionMerge::Nms;
  plan.softSigma = j.value("softSigma", 0.5f);
  plan.flip = j.value("flip", false);
  if (j.has("focus")) {
    const auto &f = j["focus"];
    plan.focusMin = PhVector2f(f[0].as<float>(), f[1].as<float>());
    plan.focusMax = PhVector2f(f[2].as<float>(), f[3].as<float>());
  }
  plan.focusOnly = j.value("focusOnly", false);
  const int every = std::max(1, j.value("every", 1));

  // "model", and "model2" for an ensemble. Gone before the engine is: their
  // sessions are the ONNX plugin's.
  std::vector<std::unique_ptr<PhObjectDetector>> owned;
  std::vector<PhObjectDetector *> detectors;
  std::string tag;
  for (const char *key : {"model", "model2"}) {
    if (!j.has(key))
      continue;
    PhModelDesc desc;
    desc.path = resolve(j[key].asString()).string();
    // Backend options as the manifest gives them ({"intraOpThreads": "1"}).
    if (j.has("options"))
      for (const auto &[option, value] : j["options"].members())
        desc.options[option] = value.asString();
    auto detector = std::make_unique<PhObjectDetector>(phCreateMlSession(desc));
    ASSERT_TRUE(detector->isValid())
        << desc.path << ": " << detector->problem();
    detector->setImageNetValues(j.value("imageNet", false));
    detector->setFreeInputSize(j.value("inputSize", 0));
    detector->setResize(resizeMode);
    std::cout << "detector: " << desc.path << std::endl;
    tag += std::filesystem::path(desc.path).stem().string() +
           (detector->imageNetValues() ? "-imagenet" : "") +
           (j.has("inputSize") ? "-" + std::to_string(detector->inputSize())
                               : std::string()) +
           "-";
    detectors.push_back(detector.get());
    owned.push_back(std::move(detector));
  }
  // What else changes what is found, for the cache's name.
  if (resizeMode != PhDetectorResize::Native)
    tag += resize + "-";
  if (plan.merge != PhDetectionMerge::Nms)
    tag += merge + "-";
  if (plan.flip)
    tag += "flip-";
  if (plan.focusMin != plan.focusMax) {
    char focus[64];
    std::snprintf(focus, sizeof focus, "focus%.2f_%.2f_%.2f_%.2f%s-",
                  plan.focusMin.x(), plan.focusMin.y(), plan.focusMax.x(),
                  plan.focusMax.y(), plan.focusOnly ? "only" : "");
    tag += focus;
  }

  struct Clip {
    std::string name;
    std::vector<std::vector<PhDetection>> frames;
    float frameTime = kFrame;
    int width = 0, height = 0;
    int forward[2] = {0, 0}, backward[2] = {0, 0};
  };
  std::vector<Clip> clips;
  double detecting = 0.0;
  int pictures = 0;
  for (const auto &c : j["clips"].elements()) {
    Clip clip;
    const std::filesystem::path file = resolve(c["file"].asString());
    clip.name = file.stem().string();
    clip.forward[0] = c["forward"][0].as<int>();
    clip.forward[1] = c["forward"][1].as<int>();
    clip.backward[0] = c["backward"][0].as<int>();
    clip.backward[1] = c["backward"][1].as<int>();
    // What the detector found, kept from the last run with this model when
    // "cache" names a folder: trying lines and trackers needs no detector.
    std::filesystem::path cached;
    if (j.has("cache")) {
      cached = resolve(j["cache"].asString()) /
               (tag + clip.name + "-" + std::to_string(every) + ".txt");
      if (std::ifstream in(cached); in) {
        size_t frames = 0;
        in >> clip.width >> clip.height >> clip.frameTime >> frames;
        clip.frames.resize(frames);
        for (auto &found : clip.frames) {
          size_t count = 0;
          in >> count;
          found.resize(count);
          for (PhDetection &d : found)
            in >> d.x >> d.y >> d.width >> d.height >> d.score >> d.label;
        }
        if (in) {
          clips.push_back(std::move(clip));
          continue;
        }
        clip.frames.clear();
      }
    }
    PhMediaDecoder decoder;
    ASSERT_TRUE(decoder.open(file.string(), true, false))
        << file << ": " << decoder.lastError();
    const double fps =
        decoder.info().frameRate > 0.0 ? decoder.info().frameRate : 30.0;
    clip.frameTime = static_cast<float>(every / fps);
    int n = 0;
    while (const auto frame = decoder.readVideoFrame()) {
      if (n++ % every)
        continue;
      clip.width = frame->width();
      clip.height = frame->height();
      const auto began = std::chrono::steady_clock::now();
      clip.frames.push_back(phDetect(detectors, *frame, plan));
      detecting += std::chrono::duration<double>(
                       std::chrono::steady_clock::now() - began)
                       .count();
      ++pictures;
    }
    std::cout << clip.name << ": " << clip.frames.size() << " pictures of "
              << clip.width << "x" << clip.height << std::endl;
    if (!cached.empty()) {
      std::filesystem::create_directories(cached.parent_path());
      std::ofstream out(cached);
      out << clip.width << " " << clip.height << " " << clip.frameTime << " "
          << clip.frames.size() << "\n";
      for (const auto &found : clip.frames) {
        out << found.size();
        for (const PhDetection &d : found)
          out << " " << d.x << " " << d.y << " " << d.width << " " << d.height
              << " " << d.score << " " << d.label;
        out << "\n";
      }
    }
    clips.push_back(std::move(clip));
  }
  detectors.clear();
  owned.clear();
  std::cout << "detector: " << pictures << " pictures, "
            << 1000.0 * detecting / std::max(pictures, 1) << " ms each\n";

  // Every stride-th picture of what was detected: a slower stream (the
  // Jetson's few a second) without detecting again.
  const int stride = std::max(1, j.value("stride", 1));
  const PhArchive &line = j["line"];
  for (const auto method : kMethods) {
    int right = 0;
    for (const Clip &clip : clips) {
      Gate gate;
      gate.track.setMethod(method);
      gate.track.setFixedStep(clip.frameTime * stride);
      const float w = static_cast<float>(clip.width);
      const float h = static_cast<float>(clip.height);
      gate.count.setLineStart(
          PhVector2f(line[0].as<float>() * w, line[1].as<float>() * h));
      gate.count.setLineEnd(
          PhVector2f(line[2].as<float>() * w, line[3].as<float>() * h));
      gate.count.setAnchor(j.value("anchor", 1.0f));
      gate.count.setMargin(j.value("margin", 0.015f) * h);
      gate.count.setClasses(j.value("count", "car/truck/bus, motorcycle"));
      std::ofstream log;
      if (logDir && *logDir) {
        log.open(std::filesystem::path(logDir) /
                 (clip.name + "-" + nameOf(method) + ".csv"));
        log << "frame,id,x,y,width,height,score,label,share,vx,vy,seen,hits\n";
      }
      for (size_t f = 0; f < clip.frames.size(); f += stride) {
        gate.step(clip.frames[f]);
        if (!log.is_open())
          continue;
        const auto tracks =
            gate.track.findOutput("tracks")->value().getAs<PhTensor>();
        for (int64_t r = 0; tracks && r < tracks->dim(0); ++r) {
          log << f;
          for (int64_t k = 0; k < tracks->dim(1); ++k)
            log << "," << tracks->floatData()[r * tracks->dim(1) + k];
          log << "\n";
        }
      }
      const int fw = gate.count.forwardCount(), bw = gate.count.backwardCount();
      const bool ok = fw >= clip.forward[0] && fw <= clip.forward[1] &&
                      bw >= clip.backward[0] && bw <= clip.backward[1];
      right += ok;
      std::cout << (ok ? "  ok   " : "  WRONG ") << nameOf(method) << " "
                << clip.name << ": in " << fw << " out " << bw << " ("
                << gate.count.findOutput("summary")->value().toString()
                << ")\n";
      EXPECT_TRUE(ok) << nameOf(method) << " " << clip.name;
    }
    std::cout << nameOf(method) << ": " << right << " of " << clips.size()
              << " clips right\n";
  }
  PhEngine::getInstance().finalize();
}
