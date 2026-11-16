#include "cv/PhMatting.hpp"

#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhTensor.hpp"
#include "device/sensor/PhSensors.hpp"
#include "ml/PhMlBackend.hpp"
#include "ml/PhMlServer.hpp"
#include "resource/cv/PhMattingResource.hpp"
#include "resource/media/PhMovieResource.hpp"
#include "resource/ml/PhModelResource.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/cv/PhMattingNode.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <mutex>
#include <thread>

#include <gtest/gtest.h>

namespace {

PhTensorSpec spec(const std::string &name, std::vector<int64_t> shape,
                  PhTensorDType dtype = PhTensorDType::Float32) {
  return {name, std::move(shape), dtype};
}

std::vector<PhTensorSpec> rvmInputs() {
  return {spec("src", {-1, 3, -1, -1}),  spec("r1i", {-1, -1, -1, -1}),
          spec("r2i", {-1, -1, -1, -1}), spec("r3i", {-1, -1, -1, -1}),
          spec("r4i", {-1, -1, -1, -1}), spec("downsample_ratio", {1})};
}
std::vector<PhTensorSpec> rvmOutputs() {
  return {spec("fgr", {-1, 3, -1, -1}),  spec("pha", {-1, 1, -1, -1}),
          spec("r1o", {-1, 16, -1, -1}), spec("r2o", {-1, 20, -1, -1}),
          spec("r3o", {-1, 40, -1, -1}), spec("r4o", {-1, 64, -1, -1})};
}

// A picture: the left half the person (green), the right the background.
std::shared_ptr<PhImage> halves(int width = 64, int height = 48) {
  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::RGB8);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      uint8_t *p = image->data() + (static_cast<size_t>(y) * width + x) * 3;
      p[0] = 30;
      p[1] = x < width / 2 ? 255 : 0;
      p[2] = 30;
    }
  return image;
}

uint8_t at(const PhImage &image, int x, int y, int channel = 0) {
  const int channels = static_cast<int>(phImageRowBytes(1, image.format()));
  return image.data()[(static_cast<size_t>(y) * image.width() + x) * channels +
                      channel];
}

// A model that says the green is the person. As RVM: it gives a red colour,
// and its memory counts the frames it has seen (each r*o one more than its
// r*i). Otherwise it gives logits, as BiRefNet does.
struct FakeRecord {
  std::mutex mutex;
  std::vector<float> memories;
  std::vector<float> downsamples;
  std::vector<std::pair<int64_t, int64_t>> sizes;
};

class FakeSession final : public PhMlSession {
public:
  FakeSession(bool recurrent, std::shared_ptr<FakeRecord> record)
      : _recurrent(recurrent), _record(std::move(record)) {}
  bool isValid() const override { return true; }
  std::vector<PhTensorSpec> inputSpecs() const override {
    return _recurrent
               ? rvmInputs()
               : std::vector<PhTensorSpec>{spec("input", {-1, 3, -1, -1})};
  }
  std::vector<PhTensorSpec> outputSpecs() const override {
    return _recurrent
               ? rvmOutputs()
               : std::vector<PhTensorSpec>{spec("output", {-1, 1, -1, -1})};
  }
  PhTensorMap run(const PhTensorMap &inputs) override {
    const auto &picture = inputs.at(_recurrent ? "src" : "input");
    const int64_t h = picture->dim(2), w = picture->dim(3);
    const float *green = picture->floatData() + h * w;
    auto alpha = std::make_shared<PhTensor>(std::vector<int64_t>{1, 1, h, w});
    for (int64_t i = 0; i < h * w; ++i)
      // RVM's values are 0..1, the other's (MODNet's kind) -1..1.
      alpha->floatData()[i] = _recurrent ? green[i] : 10.0f * green[i];
    PhTensorMap out{{_recurrent ? "pha" : "output", alpha}};
    std::lock_guard lock(_record->mutex);
    _record->sizes.emplace_back(w, h);
    if (_recurrent) {
      auto colour = PhTensor::zeros({1, 3, h, w});
      std::fill(colour->floatData(), colour->floatData() + h * w, 1.0f);
      out["fgr"] = colour;
      const float memory = inputs.at("r1i")->floatData()[0];
      _record->memories.push_back(memory);
      _record->downsamples.push_back(
          inputs.at("downsample_ratio")->floatData()[0]);
      for (int k = 1; k <= 4; ++k) {
        const float next = memory + 1.0f;
        out["r" + std::to_string(k) + "o"] =
            PhTensor::fromFloats({1, 1, 1, 1}, &next);
      }
    }
    return out;
  }

private:
  bool _recurrent;
  std::shared_ptr<FakeRecord> _record;
};

// Reads ".fakervm" and ".fakematte" files as the two fakes.
class FakeBackend final : public PhMlBackend {
public:
  std::shared_ptr<FakeRecord> record = std::make_shared<FakeRecord>();
  std::string name() const override { return "fakematting"; }
  std::vector<std::string> supportedExtensions() const override {
    return {".fakervm", ".fakematte"};
  }
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &desc) override {
    return std::make_unique<FakeSession>(
        std::filesystem::path(desc.path).extension() == ".fakervm", record);
  }
};

class FakeCamera final : public PhSensorSourceResource {
public:
  FakeCamera() { setSensors({color}); }
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");
  void show(std::shared_ptr<PhImage> image) {
    PhCameraFrame frame;
    frame.image = std::move(image);
    color->publish(std::move(frame));
  }
};

bool waitFor(const std::function<bool()> &condition, double seconds = 6.0) {
  const auto start = std::chrono::steady_clock::now();
  while (std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
             .count() < seconds) {
    if (condition())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return condition();
}

std::filesystem::path env(const char *name) {
  const char *value = std::getenv(name);
  return value ? std::filesystem::path(value) : std::filesystem::path();
}

} // namespace

TEST(PhMatting, TheModelsAreToldApartByWhatTheyTakeAndGive) {
  const PhMattingModel rvm = phMattingModelOf(rvmInputs(), rvmOutputs());
  ASSERT_TRUE(rvm.valid()) << rvm.error;
  EXPECT_TRUE(rvm.recurrent);
  EXPECT_EQ(rvm.picture, "src");
  EXPECT_EQ(rvm.alpha, "pha");
  EXPECT_EQ(rvm.foreground, "fgr");
  EXPECT_EQ(rvm.values, PhMattingValues::Unit);

  // MODNet: any size, centred values.
  const PhMattingModel modnet = phMattingModelOf(
      {spec("input", {-1, 3, -1, -1})}, {spec("output", {-1, 1, -1, -1})});
  ASSERT_TRUE(modnet.valid()) << modnet.error;
  EXPECT_FALSE(modnet.recurrent);
  EXPECT_EQ(modnet.width, 0);
  EXPECT_EQ(modnet.values, PhMattingValues::Centered);
  EXPECT_TRUE(modnet.foreground.empty());

  // BiRefNet: 1024 square, ImageNet's values.
  const PhMattingModel biref =
      phMattingModelOf({spec("input_image", {1, 3, 1024, 1024})},
                       {spec("output_image", {1, 1, 1024, 1024})});
  ASSERT_TRUE(biref.valid()) << biref.error;
  EXPECT_EQ(biref.width, 1024);
  EXPECT_EQ(biref.values, PhMattingValues::ImageNet);
  EXPECT_EQ(biref.alpha, "output_image");

  // MediaPipe's selfie segmenter: small, as it is; and laid out NHWC too.
  const PhMattingModel selfie =
      phMattingModelOf({spec("pixel_values", {-1, 3, 256, 256})},
                       {spec("alphas", {-1, 1, 256, 256})});
  EXPECT_EQ(selfie.values, PhMattingValues::Unit);
  const PhMattingModel nhwc = phMattingModelOf(
      {spec("input", {1, 256, 256, 3})}, {spec("output", {1, 256, 256, 1})});
  ASSERT_TRUE(nhwc.valid()) << nhwc.error;
  EXPECT_TRUE(nhwc.nhwc);
  EXPECT_EQ(nhwc.width, 256);

  // What is not one says why.
  EXPECT_FALSE(phMattingModelOf({spec("input", {1, 3, 256, 256})},
                                {spec("segments", {1, 6, 256, 256})})
                   .valid());
  EXPECT_FALSE(phMattingModelOf({spec("a", {1, 3, 8, 8}), spec("b", {1})},
                                {spec("out", {1, 1, 8, 8})})
                   .valid());
  auto half = rvmInputs();
  half[0].dtype = PhTensorDType::Float16;
  const PhMattingModel fp16 = phMattingModelOf(half, rvmOutputs());
  EXPECT_FALSE(fp16.valid());
  EXPECT_NE(fp16.error.find("fp32"), std::string::npos) << fp16.error;
  EXPECT_FALSE(
      phMattingModelOf({spec("tokens", {1, 77})}, {spec("out", {1, 512})})
          .valid());
}

TEST(PhMatting, EachModelLooksAtThePictureAtItsOwnSize) {
  const PhMattingModel rvm = phMattingModelOf(rvmInputs(), rvmOutputs());
  PhMattingSettings settings;
  // RVM sees the shorter side at 288 and is given the picture itself...
  auto size = phMattingInputSize(rvm, settings, 1920, 1080);
  EXPECT_EQ(size.width, 1920);
  EXPECT_EQ(size.height, 1080);
  EXPECT_NEAR(size.downsample, 288.0f / 1080.0f, 1e-6f);
  // ... up to 1920 across.
  size = phMattingInputSize(rvm, settings, 3840, 2160);
  EXPECT_EQ(size.width, 1920);
  EXPECT_EQ(size.height, 1080);
  settings.resolution = 2000;
  EXPECT_EQ(phMattingInputSize(rvm, settings, 640, 480).downsample, 1.0f);

  // MODNet: the shorter side at 512, in steps of 32.
  const PhMattingModel modnet = phMattingModelOf(
      {spec("input", {-1, 3, -1, -1})}, {spec("output", {-1, 1, -1, -1})});
  settings.resolution = 0;
  size = phMattingInputSize(modnet, settings, 720, 480);
  EXPECT_EQ(size.width, 768);
  EXPECT_EQ(size.height, 512);
  settings.resolution = 256;
  size = phMattingInputSize(modnet, settings, 1920, 1080);
  EXPECT_EQ(size.width, 448);
  EXPECT_EQ(size.height, 256);

  // A fixed model takes its own.
  const PhMattingModel biref =
      phMattingModelOf({spec("input_image", {1, 3, 1024, 1024})},
                       {spec("output_image", {1, 1, 1024, 1024})});
  size = phMattingInputSize(biref, settings, 720, 480);
  EXPECT_EQ(size.width, 1024);
  EXPECT_EQ(size.height, 1024);
}

TEST(PhMatting, ThePictureGoesInAsTheModelWantsIt) {
  // 4x2, each 2x2 block one colour: shrunk to 2x1, each output pixel is its
  // block's average.
  PhImage picture(4, 2, PhPixelFormat::RGB8);
  for (int y = 0; y < 2; ++y)
    for (int x = 0; x < 4; ++x) {
      uint8_t *p = picture.data() + (y * 4 + x) * 3;
      p[0] = x < 2 ? static_cast<uint8_t>(y == 0 ? 0 : 254) : 255;
      p[1] = 0;
      p[2] = 51;
    }
  auto unit = phMattingInput(picture, 2, 1, false, PhMattingValues::Unit);
  ASSERT_TRUE(unit);
  EXPECT_EQ(unit->shape(), (std::vector<int64_t>{1, 3, 1, 2}));
  EXPECT_NEAR(unit->floatData()[0], 127.0f / 255.0f, 1e-5f); // R, left
  EXPECT_NEAR(unit->floatData()[1], 1.0f, 1e-5f);            // R, right
  EXPECT_NEAR(unit->floatData()[4], 0.2f, 1e-5f);            // B, left

  auto centred = phMattingInput(picture, 2, 1, true, PhMattingValues::Centered);
  EXPECT_EQ(centred->shape(), (std::vector<int64_t>{1, 1, 2, 3}));
  EXPECT_NEAR(centred->floatData()[3], 1.0f, 1e-5f);  // R, right
  EXPECT_NEAR(centred->floatData()[1], -1.0f, 1e-5f); // G, left
  auto imagenet =
      phMattingInput(picture, 2, 1, false, PhMattingValues::ImageNet);
  EXPECT_NEAR(imagenet->floatData()[4], -0.406f / 0.225f + 0.2f / 0.225f,
              1e-4f); // B
  // Any 8-bit picture: BGR is read as what it is.
  PhImage bgr(1, 1, PhPixelFormat::BGR8);
  bgr.data()[0] = 255; // blue
  auto fromBgr = phMattingInput(bgr, 1, 1, false, PhMattingValues::Unit);
  ASSERT_TRUE(fromBgr);
  EXPECT_NEAR(fromBgr->floatData()[0], 0.0f, 1e-6f);
  EXPECT_NEAR(fromBgr->floatData()[2], 1.0f, 1e-6f);
}

TEST(PhMatting, TheAlphaComesUpToThePicture) {
  // 2x1 logits: very sure of the left, very sure it is not the right.
  const float logits[] = {12.0f, -12.0f};
  auto tensor = PhTensor::fromFloats({1, 1, 1, 2}, logits);
  auto matte = phMatteFromTensor(*tensor, 8, 2, true, 0.0f, 1.0f);
  ASSERT_TRUE(matte);
  EXPECT_EQ(matte->format(), PhPixelFormat::R8);
  EXPECT_EQ(at(*matte, 0, 0), 255);
  EXPECT_EQ(at(*matte, 7, 1), 0);
  // Between, it rises as the two centres are crossed.
  EXPECT_GT(at(*matte, 3, 0), at(*matte, 4, 0));

  // Clipped as a keyer's.
  const float alpha[] = {0.1f, 0.5f, 0.9f};
  auto plain = PhTensor::fromFloats({1, 1, 3}, alpha);
  auto clipped = phMatteFromTensor(*plain, 3, 1, false, 0.2f, 0.8f);
  EXPECT_EQ(at(*clipped, 0, 0), 0);
  EXPECT_EQ(at(*clipped, 1, 0), 128);
  EXPECT_EQ(at(*clipped, 2, 0), 255);
}

TEST(PhMatting, TheEdgesLoseTheBackgroundsColour) {
  // A red person against blue, with a soft edge 8 pixels wide: the picture
  // there is a blend of the two.
  constexpr int w = 512, h = 256;
  PhImage picture(w, h, PhPixelFormat::RGB8), alpha(w, h, PhPixelFormat::R8);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      const float a = std::clamp((290.0f - x) / 8.0f, 0.0f, 1.0f);
      uint8_t *p = picture.data() + (y * w + x) * 3;
      p[0] = static_cast<uint8_t>(std::lround(220.0f * a));
      p[1] = 20;
      p[2] = static_cast<uint8_t>(std::lround(220.0f * (1.0f - a)));
      alpha.data()[y * w + x] = static_cast<uint8_t>(std::lround(255.0f * a));
    }
  auto foreground = phEstimateForeground(picture, alpha);
  ASSERT_TRUE(foreground);
  // Half way through the edge the picture is half blue; the person is not.
  const int x = 286, y = 128;
  EXPECT_GT(at(picture, x, y, 2), 100);
  EXPECT_LT(at(*foreground, x, y, 2), 50);
  EXPECT_GT(at(*foreground, x, y, 0), 170);
  // Where the person is whole, the picture is the person.
  EXPECT_EQ(at(*foreground, 10, y, 0), at(picture, 10, y, 0));

  PhMatte matte{std::make_shared<PhImage>(alpha.width(), alpha.height(),
                                          PhPixelFormat::R8),
                foreground};
  std::copy(alpha.data(), alpha.data() + w * h, matte.alpha->data());
  auto cutout = phCutout(picture, matte);
  ASSERT_TRUE(cutout);
  EXPECT_EQ(cutout->format(), PhPixelFormat::RGBA8);
  EXPECT_EQ(at(*cutout, x, y, 3), at(alpha, x, y));
  EXPECT_EQ(at(*cutout, x, y, 0), at(*foreground, x, y, 0));
}

TEST(PhMatting, AVideoModelRemembersTheFramesBefore) {
  auto record = std::make_shared<FakeRecord>();
  PhMatting matting(std::make_unique<FakeSession>(true, record));
  ASSERT_TRUE(matting.model().valid()) << matting.model().error;
  PhMattingSettings settings;
  PhMatte matte;
  std::string error;
  auto picture = halves(64, 48);
  for (int i = 0; i < 3; ++i)
    ASSERT_TRUE(matting.run(*picture, settings, matte, error)) << error;
  EXPECT_EQ(record->memories, (std::vector<float>{0.0f, 1.0f, 2.0f}));
  EXPECT_NEAR(record->downsamples.back(), 1.0f, 1e-6f); // 48 < 288
  // The person, with RVM's own colour.
  ASSERT_TRUE(matte.alpha && matte.foreground);
  EXPECT_EQ(at(*matte.alpha, 5, 5), 255);
  EXPECT_EQ(at(*matte.alpha, 60, 5), 0);
  EXPECT_EQ(at(*matte.foreground, 60, 5, 0), 255);

  // Another size is another video; so is a cut.
  auto larger = halves(80, 48);
  ASSERT_TRUE(matting.run(*larger, settings, matte, error));
  EXPECT_EQ(record->memories.back(), 0.0f);
  ASSERT_TRUE(matting.run(*larger, settings, matte, error));
  EXPECT_EQ(record->memories.back(), 1.0f);
  matting.reset();
  ASSERT_TRUE(matting.run(*larger, settings, matte, error));
  EXPECT_EQ(record->memories.back(), 0.0f);
}

TEST(PhMatting, APictureModelsLogitsAreReadAsAlpha) {
  auto record = std::make_shared<FakeRecord>();
  PhMatting matting(std::make_unique<FakeSession>(false, record));
  ASSERT_TRUE(matting.model().valid());
  PhMattingSettings settings;
  settings.resolution = 64;
  PhMatte matte;
  std::string error;
  auto picture = halves(128, 96);
  ASSERT_TRUE(matting.run(*picture, settings, matte, error)) << error;
  // Looked at with the shorter side 64 (in steps of 32), alpha at the
  // picture's size.
  EXPECT_EQ(record->sizes.back(), (std::pair<int64_t, int64_t>{96, 64}));
  ASSERT_TRUE(matte.alpha);
  EXPECT_EQ(matte.alpha->width(), 128);
  EXPECT_EQ(at(*matte.alpha, 10, 10), 255);
  EXPECT_EQ(at(*matte.alpha, 120, 10), 0);
  // The colour estimated, the person's own where it is whole.
  ASSERT_TRUE(matte.foreground);
  EXPECT_EQ(at(*matte.foreground, 10, 10, 1), 255);
  settings.decontaminate = false;
  ASSERT_TRUE(matting.run(*picture, settings, matte, error));
  EXPECT_FALSE(matte.foreground);
}

TEST(PhMatting, NoModelSaysSo) {
  PhMatting matting(nullptr);
  PhMatte matte;
  std::string error;
  EXPECT_FALSE(matting.run(*halves(), {}, matte, error));
  EXPECT_FALSE(error.empty());
}

namespace {

class PhMattingFixture : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() {
    _ready = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed";
    ml = PhEngine::getInstance().findSubsystem<PhMlServer>();
    ASSERT_NE(ml, nullptr);
    backend = std::make_shared<FakeBackend>();
    ml->registerBackend(backend);
  }
  void TearDown() override {
    if (_ready && ml)
      ml->unregisterBackend("fakematting");
  }
  std::shared_ptr<PhModelResource> model(const char *file) {
    auto resource = std::make_shared<PhModelResource>();
    resource->loadSource(file);
    return resource;
  }

  PhMlServer *ml = nullptr;
  std::shared_ptr<FakeBackend> backend;
};

bool PhMattingFixture::_ready = false;

} // namespace

TEST_F(PhMattingFixture, ACameraIsCutOut) {
  auto camera = std::make_shared<FakeCamera>();
  auto matting = std::make_shared<PhMattingResource>();
  EXPECT_EQ(matting->sensorChoices(), "");
  matting->setSource(
      PhRef<PhResource>(std::static_pointer_cast<PhResource>(camera)));
  EXPECT_TRUE(matting->hasDeviceSource());
  EXPECT_EQ(matting->sensorChoices(), "Color");
  matting->enable();
  EXPECT_TRUE(waitFor([&] {
    return matting->getStatus().message.find("model") != std::string::npos;
  })) << matting->getStatus().message;
  EXPECT_FALSE(matting->isStreaming());

  matting->setModel(PhRef<PhModelResource>(model("person.fakervm")));
  const auto cutout = matting->find<PhCameraSensor>("Cutout");
  const auto matte = matting->find<PhCameraSensor>("Matte");
  ASSERT_TRUE(cutout && matte);
  auto picture = halves();
  ASSERT_TRUE(waitFor([&] {
    camera->show(picture);
    const auto frame = cutout->latest();
    return frame && frame->image;
  })) << matting->getStatus().message;
  const auto cut = cutout->latest()->image;
  EXPECT_EQ(cut->format(), PhPixelFormat::RGBA8);
  EXPECT_EQ(at(*cut, 5, 5, 3), 255); // the person
  EXPECT_EQ(at(*cut, 60, 5, 3), 0);  // the background
  EXPECT_EQ(at(*cut, 5, 5, 0), 255); // in RVM's colour
  ASSERT_TRUE(waitFor([&] { return matte->latest() != nullptr; }));
  EXPECT_EQ(matte->latest()->image->format(), PhPixelFormat::R8);
  EXPECT_TRUE(matting->isStreaming());
  EXPECT_TRUE(waitFor([&] {
    return matting->getStatus().message.find("Robust Video Matting") !=
           std::string::npos;
  })) << matting->getStatus().message;
  // It remembers the frames it has matted.
  ASSERT_TRUE(waitFor([&] {
    camera->show(picture);
    std::lock_guard lock(backend->record->mutex);
    return backend->record->memories.size() >= 3 &&
           backend->record->memories.back() >= 2.0f;
  }));

  // Nor can it cut out itself.
  matting->setSource(
      PhRef<PhResource>(std::static_pointer_cast<PhResource>(matting)));
  EXPECT_EQ(matting->getSource().get(), camera.get());

  // A model that is not one says why, and stops.
  matting->setModel(PhRef<PhModelResource>(model("words.onnx.missing")));
  EXPECT_TRUE(waitFor([&] { return !matting->isStreaming(); }));
  matting->disable();
  EXPECT_EQ(matting->getStatus(), PhDiagnostic::notInUse());
}

TEST_F(PhMattingFixture, TheNodeCutsOutAPicture) {
  PhMattingNode node;
  auto picture = halves(128, 96);
  node.findInput("image")->setValue(PhVariant(picture));
  ASSERT_TRUE(node.prepareJob());
  node.runJob();
  node.publishResult();
  EXPECT_NE(node.findOutput("error")->value().toString(), "");

  node.setModel(PhRef<PhModelResource>(model("person.fakematte")));
  ASSERT_TRUE(node.prepareJob()); // the settings changed
  node.runJob();
  node.publishResult();
  EXPECT_EQ(node.findOutput("error")->value().toString(), "");
  const auto cut = node.findOutput("image")->value().getAs<PhImage>();
  const auto matte = node.findOutput("matte")->value().getAs<PhImage>();
  ASSERT_TRUE(cut && matte);
  EXPECT_EQ(cut->format(), PhPixelFormat::RGBA8);
  EXPECT_EQ(at(*cut, 10, 10, 3), 255);
  EXPECT_EQ(at(*cut, 120, 10, 3), 0);
  EXPECT_EQ(at(*matte, 10, 10), 255);
  // The same picture again is not looked at again.
  EXPECT_FALSE(node.prepareJob());
}

// The real models on a picture, against what the same steps in Python with
// onnxruntime and OpenCV found (scratch/tools/ref.py). Set
// PHANTOM_MATTING_MODELS (a folder with rvm_mobilenetv3_fp32.onnx,
// modnet.onnx, selfie.onnx and, slow, birefnet_lite.onnx -- any of them),
// PHANTOM_MATTING_IMAGE and PHANTOM_MATTING_REFERENCE (the folder of the
// reference's alpha PNGs, named after the models); PHANTOM_MATTING_DUMP, a
// folder, to have the cutouts written there.
TEST(PhMattingModels, TheModelsMatteAsTheReferenceDid) {
  const auto models = env("PHANTOM_MATTING_MODELS");
  const auto imagePath = env("PHANTOM_MATTING_IMAGE");
  const auto reference = env("PHANTOM_MATTING_REFERENCE");
  if (models.empty() || imagePath.empty() || reference.empty())
    GTEST_SKIP() << "PHANTOM_MATTING_* are not set";
  ASSERT_TRUE(PhEngine::getInstance().initialize());
  PhMlServer *ml = PhEngine::getInstance().findSubsystem<PhMlServer>();
  ASSERT_NE(ml, nullptr);
  PhImage picture(imagePath.string().c_str());
  ASSERT_TRUE(picture.isValid());

  int tried = 0;
  for (const char *name :
       {"rvm_mobilenetv3_fp32", "modnet", "selfie", "birefnet_lite"}) {
    const auto file = models / (std::string(name) + ".onnx");
    if (!std::filesystem::exists(file))
      continue;
    ++tried;
    PhModelDesc desc;
    desc.path = file.string();
    auto session = ml->createSession(desc);
    ASSERT_TRUE(session) << "no ML backend reads .onnx (PH_ENABLE_ONNXRUNTIME)";
    PhMatting matting(std::move(session));
    ASSERT_TRUE(matting.model().valid())
        << name << ": " << matting.model().error;
    PhMattingSettings settings;
    PhMatte matte;
    std::string error;
    // RVM settles over a few frames of the same picture, as the reference did.
    const int runs = matting.model().recurrent ? 4 : 1;
    for (int i = 0; i < runs; ++i)
      ASSERT_TRUE(matting.run(picture, settings, matte, error)) << error;

    const std::string stem =
        name == std::string("rvm_mobilenetv3_fp32")
            ? "rvm"
            : (name == std::string("birefnet_lite") ? "birefnet" : name);
    PhImage expected((reference / (stem + ".png")).string().c_str());
    ASSERT_TRUE(expected.isValid()) << stem;
    auto expectedAlpha = PhImageOps::convert(expected, PhPixelFormat::R8);
    ASSERT_EQ(expectedAlpha->width(), matte.alpha->width());
    double difference = 0.0;
    int64_t both = 0, either = 0;
    const size_t n = static_cast<size_t>(picture.width()) * picture.height();
    for (size_t i = 0; i < n; ++i) {
      const int a = matte.alpha->data()[i], b = expectedAlpha->data()[i];
      difference += std::abs(a - b) / 255.0;
      both += a > 127 && b > 127;
      either += a > 127 || b > 127;
    }
    const double mean = difference / static_cast<double>(n);
    const double overlap = either ? static_cast<double>(both) / either : 1.0;
    EXPECT_LT(mean, 0.01) << stem;
    EXPECT_GT(overlap, 0.95) << stem;
    // PHANTOM_MATTING_DUMP: the cutouts, to look at.
    if (const auto dump = env("PHANTOM_MATTING_DUMP"); !dump.empty())
      phCutout(picture, matte)
          ->save((dump / (stem + "_cutout.png")).string().c_str());
    std::printf("%s: %s, mean difference %.4f, overlap %.4f, model %.0f ms\n",
                stem.c_str(), matting.model().describe().c_str(), mean, overlap,
                matting.modelMilliseconds());
  }
  EXPECT_GT(tried, 0) << "no model in " << models;
  PhEngine::getInstance().finalize();
}

// A movie through the Matting asset with Robust Video Matting, as it would be
// played in a scene. Set PHANTOM_MATTING_MODELS (with
// rvm_mobilenetv3_fp32.onnx) and PHANTOM_MATTING_MOVIE (a movie of a person).
TEST(PhMattingModels, AMovieIsCutOutAsItPlays) {
  const auto models = env("PHANTOM_MATTING_MODELS");
  const auto moviePath = env("PHANTOM_MATTING_MOVIE");
  if (models.empty() || moviePath.empty())
    GTEST_SKIP() << "PHANTOM_MATTING_MODELS / PHANTOM_MATTING_MOVIE not set";
  ASSERT_TRUE(PhEngine::getInstance().initialize());
  {
    auto movie = std::make_shared<PhMovieResource>();
    ASSERT_TRUE(movie->loadSource(moviePath.string()));
    auto model = std::make_shared<PhModelResource>();
    model->loadSource((models / "rvm_mobilenetv3_fp32.onnx").string());
    auto matting = std::make_shared<PhMattingResource>();
    matting->setSource(
        PhRef<PhResource>(std::static_pointer_cast<PhResource>(movie)));
    matting->setModel(PhRef<PhModelResource>(model));
    EXPECT_FALSE(matting->hasDeviceSource());
    matting->enable();
    const auto cutout = matting->find<PhCameraSensor>("Cutout");
    ASSERT_TRUE(waitFor([&] { return cutout->frameCount() > 0; }, 20.0))
        << matting->getStatus().message;
    // A few seconds of it: frames keep coming, each with someone in it.
    const uint64_t first = cutout->frameCount();
    std::this_thread::sleep_for(std::chrono::seconds(4));
    const uint64_t frames = cutout->frameCount() - first;
    EXPECT_GT(frames, 8u) << matting->getStatus().message;
    const auto picture = cutout->latest()->image;
    ASSERT_TRUE(picture);
    EXPECT_EQ(picture->format(), PhPixelFormat::RGBA8);
    size_t person = 0;
    const size_t n = static_cast<size_t>(picture->width()) * picture->height();
    for (size_t i = 0; i < n; ++i)
      person += picture->data()[i * 4 + 3] > 127;
    const double share = static_cast<double>(person) / static_cast<double>(n);
    EXPECT_GT(share, 0.01);
    EXPECT_LT(share, 0.6);
    std::printf("%s; %.1f frames a second, %.1f%% person\n",
                matting->getStatus().message.c_str(), frames / 4.0,
                share * 100.0);
    if (const auto dump = env("PHANTOM_MATTING_DUMP"); !dump.empty())
      picture->save((dump / "movie_cutout.png").string().c_str());
    matting->disable();
  }
  PhEngine::getInstance().finalize();
}
