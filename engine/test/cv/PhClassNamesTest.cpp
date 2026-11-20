#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhTensor.hpp>
#include <cv/PhClassNames.hpp>
#include <cv/PhDetectionTracking.hpp>
#include <cv/PhLineCounting.hpp>
#include <cv/PhObjectDetection.hpp>
#include <ml/PhMlBackend.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/cv/PhCountCrossingsNode.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>

#include <gtest/gtest.h>

// A detector trained on its own data has classes of its own: their names come
// with the model asset, in the model, or beside it, and everything that names
// a class -- what is kept, what is counted, what is shown -- reads them.
namespace {

using Names = std::vector<std::string>;

} // namespace

TEST(PhClassNames, ReadsALineEachOrCommas) {
  EXPECT_EQ(phParseClassNames("car\nkei\r\ntrailer\n\n"),
            (Names{"car", "kei", "trailer"}));
  EXPECT_EQ(phParseClassNames("car, kei , trailer"),
            (Names{"car", "kei", "trailer"}));
  EXPECT_EQ(phParseClassNames("\xEF\xBB\xBF" "car\nkei"), (Names{"car", "kei"}));
  EXPECT_TRUE(phParseClassNames("  \n ").empty());
}

TEST(PhClassNames, ReadsJsonListsAndMaps) {
  EXPECT_EQ(phParseClassNames(R"(["car", "kei"])"), (Names{"car", "kei"}));
  EXPECT_EQ(phParseClassNames(R"({"0": "car", "2": "trailer"})"),
            (Names{"car", "", "trailer"}));
  // A Hugging Face config.json.
  EXPECT_EQ(phParseClassNames(
                R"({"model_type": "rf_detr", "id2label": {"0": "car", "1": "kei"}})"),
            (Names{"car", "kei"}));
  // COCO's categories, by id: what D-FINE and RF-DETR train their labels as.
  EXPECT_EQ(phParseClassNames(
                R"({"categories": [{"id": 1, "name": "car"}, {"id": 2, "name": "kei"}]})"),
            (Names{"", "car", "kei"}));
}

TEST(PhClassNames, ReadsWhatUltralyticsAndYoloYamlWrite) {
  EXPECT_EQ(phParseClassNames("{0: 'car', 1: 'kei', 2: \"trailer\"}"),
            (Names{"car", "kei", "trailer"}));
  EXPECT_EQ(phParseClassNames("['car', 'kei']"), (Names{"car", "kei"}));
  EXPECT_EQ(phParseClassNames("path: ../data\ntrain: images/train\nnc: 2\n"
                              "names: ['car', 'kei']\n"),
            (Names{"car", "kei"}));
  EXPECT_EQ(phParseClassNames("train: images\nnames:\n  0: car\n  1: kei\n"
                              "download: none\n"),
            (Names{"car", "kei"}));
  EXPECT_EQ(phParseClassNames("names:\n  - car\n  - 'kei'\n"),
            (Names{"car", "kei"}));
}

// An empty name keeps its place: the indices are what the model gives.
TEST(PhClassNames, AGapKeepsItsPlace) {
  EXPECT_EQ(phParseClassNames("car, , trailer"),
            (Names{"car", "", "trailer"}));
  EXPECT_EQ(phParseClassNames(phJoinClassNames({"car", "", "trailer"})),
            (Names{"car", "", "trailer"}));
}

TEST(PhClassNames, NamesAndIndicesBothWays) {
  const Names names{"car", "Kei", ""};
  EXPECT_EQ(phClassName(names, 1), "Kei");
  EXPECT_EQ(phClassName(names, 2), "class 2");
  EXPECT_EQ(phClassName(names, 7), "class 7");
  EXPECT_EQ(phClassIndex(names, " kei "), 1);
  EXPECT_EQ(phClassIndex(names, "truck"), -1);
  // None given: COCO's.
  EXPECT_EQ(phClassName({}, 2), "car");
  EXPECT_EQ(phClassIndex({}, "truck"), 7);
  EXPECT_EQ(phClassName({}, 500), "class 500");
}

TEST(PhClassNames, FromTheModelsMetadata) {
  EXPECT_EQ(phClassNamesOfMetadata({{"stride", "32"},
                                    {"names", "{0: 'car', 1: 'kei'}"}}),
            (Names{"car", "kei"}));
  EXPECT_EQ(phClassNamesOfMetadata({{"classes", "car,kei"}}),
            (Names{"car", "kei"}));
  EXPECT_TRUE(phClassNamesOfMetadata({{"author", "me"}}).empty());
}

TEST(PhClassNames, FromAFileBesideTheModel) {
  namespace fs = std::filesystem;
  const fs::path folder =
      fs::temp_directory_path() / "PhClassNamesTest.FromAFileBesideTheModel";
  fs::remove_all(folder);
  fs::create_directories(folder);
  const fs::path model = folder / "gate.onnx";
  std::ofstream(model) << "not a model";
  EXPECT_TRUE(phClassNamesBeside(model.string()).empty());

  std::ofstream(folder / "data.yaml") << "names: [car, kei]\n";
  EXPECT_EQ(phClassNamesBeside(model.string()), (Names{"car", "kei"}));
  // The model's own file comes first.
  std::ofstream(folder / "gate.names") << "car\nkei\ntrailer\n";
  EXPECT_EQ(phClassNamesBeside(model.string()),
            (Names{"car", "kei", "trailer"}));
  fs::remove_all(folder);
}

// ---- Detectors with classes of their own ----

namespace {

constexpr int kSide = 64;
constexpr int kAnchors = 8 * 8 + 4 * 4 + 2 * 2;

// A YOLOX of three classes whose model says their names, finding one box of
// class `label`.
class ThreeClassSession final : public PhMlSession {
public:
  explicit ThreeClassSession(int label, std::string names = "")
      : _label(label), _names(std::move(names)) {}
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return {{"images", {1, 3, kSide, kSide}, PhTensorDType::Float32}};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return {{"output", {1, kAnchors, 8}, PhTensorDType::Float32}};
  }
  PhTensorMap run(const PhTensorMap &) override {
    auto head = PhTensor::zeros({1, kAnchors, 8});
    // The coarsest grid's first cell: a 32 square at its centre.
    float *r = head->floatData() + (64 + 16) * 8;
    r[0] = 0.5f;
    r[1] = 0.5f;
    r[2] = 0.0f;
    r[3] = 0.0f;
    r[4] = 0.9f;
    r[5 + _label] = 0.9f;
    return {{"output", head}};
  }
  std::map<std::string, std::string> metadata() const override {
    if (_names.empty())
      return {};
    return {{"names", _names}};
  }

private:
  int _label;
  std::string _names;
};

PhImage grey() {
  PhImage picture(kSide, kSide, PhPixelFormat::RGB8);
  for (int y = 0; y < kSide; ++y)
    for (int x = 0; x < kSide; ++x)
      picture.setPixel(x, y, PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  return picture;
}

} // namespace

// The names the model carries are its classes'; names given win over them,
// and none given again falls back to them.
TEST(PhClassNames, ADetectorReadsItsModelsNames) {
  PhObjectDetector detector(std::make_unique<ThreeClassSession>(
      2, "{0: 'car', 1: 'kei', 2: 'trailer'}"));
  ASSERT_TRUE(detector.isValid());
  EXPECT_EQ(detector.classCount(), 3);
  EXPECT_EQ(detector.classNames(), (Names{"car", "kei", "trailer"}));

  detector.setClassNames({"normal", "light", "towed"});
  EXPECT_EQ(detector.classNames(), (Names{"normal", "light", "towed"}));
  detector.setClassNames({});
  EXPECT_EQ(detector.classNames(), (Names{"car", "kei", "trailer"}));

  // A model that says nothing has none of its own: COCO's are taken.
  PhObjectDetector nameless(std::make_unique<ThreeClassSession>(2));
  EXPECT_TRUE(nameless.classNames().empty());
}

// What to keep is asked by the model's own names, not COCO's: class 2 is a
// trailer here, not a car.
TEST(PhClassNames, KeepsClassesByTheModelsNames) {
  PhObjectDetector detector(std::make_unique<ThreeClassSession>(
      2, "{0: 'car', 1: 'kei', 2: 'trailer'}"));
  const PhImage picture = grey();
  PhDetectionPlan plan;
  plan.minScore = 0.3f;
  plan.classes = {"trailer"};
  auto found = phDetect({&detector}, picture, plan);
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(phClassName(detector.classNames(), found[0].label), "trailer");

  plan.classes = {"car"};
  EXPECT_TRUE(phDetect({&detector}, picture, plan).empty());
}

// A bare DETR head of 91 classes of its own is not COCO's category ids: its
// logit 3 is its class 3.
TEST(PhClassNames, ABareHeadWithNamesKeepsItsIndices) {
  std::vector<float> logits(91, -9.0f), boxes{0.5f, 0.5f, 0.2f, 0.2f};
  logits[3] = 2.0f;
  const auto l = PhTensor::fromFloats({1, 1, 91}, logits.data());
  const auto b = PhTensor::fromFloats({1, 1, 4}, boxes.data());
  const auto coco = phDecodeDetrHead(*l, *b, 100, 100, 0.3f, true);
  ASSERT_EQ(coco.size(), 1u);
  EXPECT_EQ(phCocoLabel(coco[0].label), "car"); // COCO's category 3
  const auto own = phDecodeDetrHead(*l, *b, 100, 100, 0.3f, false);
  ASSERT_EQ(own.size(), 1u);
  EXPECT_EQ(own[0].label, 3);
}

// Counting groups the model's own classes: kei and car are one group, a
// trailer is not counted, and each is said by its own name.
TEST(PhClassNames, CountsByTheModelsNames) {
  PhLineCounterOptions options;
  options.start = PhVector2f(0.0f, 240.0f);
  options.end = PhVector2f(640.0f, 240.0f);
  options.classes = "car/kei, bike";
  options.names = {"car", "kei", "trailer", "bike"};
  PhLineCounter counter(options);
  for (int step = 0; step < 40; ++step) {
    std::vector<PhTrackedDetection> tracks;
    for (const auto &[id, label, x] :
         {std::tuple{1, 1, 100.0f}, std::tuple{2, 2, 300.0f}}) {
      PhTrackedDetection t;
      t.id = id;
      t.x = x;
      t.y = 120.0f + 4.0f * step;
      t.width = 100.0f;
      t.height = 80.0f;
      t.score = 0.8f;
      t.label = t.foundAs = label;
      t.seen = true;
      t.hits = 10;
      tracks.push_back(t);
    }
    counter.update(tracks);
  }
  EXPECT_EQ(counter.forwardCount(), 1);
  EXPECT_EQ(counter.tally().at(1).first, 1); // kei, counted
  EXPECT_EQ(counter.tally().at(2).first, 1); // trailer, only tallied
}

// Count Crossings takes Detect Objects' names, and says a crossing by them.
TEST(PhClassNames, CountCrossingsSaysTheModelsNames) {
  PhCountCrossingsNode count;
  count.setLineStart(PhVector2f(0.0f, 240.0f));
  count.setLineEnd(PhVector2f(640.0f, 240.0f));
  count.setClasses("kei");
  count.findInput("names")->setValue(std::string("car, kei, trailer"));
  const uint64_t seen = count.findOutput("forward")->revision();
  for (int step = 0; step < 40; ++step) {
    const float row[13] = {1,  100, 120.0f + 4.0f * step, 100, 80, 0.8f, 1,
                           1,  0,   0,                     1,   10, 1};
    count.findInput("tracks")->setValue(
        PhVariant(PhTensor::fromFloats({1, 13}, row)));
    count.findInput("step")->receivePulse(PhVariant(true));
    count.process();
  }
  EXPECT_EQ(count.forwardCount(), 1);
  EXPECT_NE(count.findOutput("forward")->revision(), seen);
  EXPECT_EQ(count.findOutput("label")->value().toString(), "kei");
  EXPECT_NE(count.findOutput("summary")->value().toString().find("kei enter 1"),
            std::string::npos);
}
