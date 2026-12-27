#include <PhEngine.hpp>
#include <media/PhMediaDecoder.hpp>
#include <output/PhMovieRender.hpp>
#include <output/PhOutputBindings.hpp>
#include <output/PhOutputServer.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/media/PhMovieResource.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>
#include <scene/composite/components/PhOutputLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhMovieFile.hpp"
#include "PhMovieFileOutputResource.hpp"
#include "PhMovieFileOutputTarget.hpp"
#include "PhMp4MovieCodec.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#ifndef _WIN32
#include <csignal>

#include <sys/resource.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 240;
constexpr double kFps = 30.0;
constexpr int kSamplesPerFrame = 1600;
// Recordings do not start at zero on the output's timeline.
constexpr int kFirst = 9;

struct Movie {
  bool opened = false;
  std::string error;
  PhMediaDecoder::Info info;
  std::vector<double> times;
  std::vector<int> levels; // of the picture's middle
  int64_t samples = 0;
};

// What this machine's own demuxer makes of a file.
Movie read(const fs::path &path) {
  Movie movie;
  PhMediaDecoder decoder;
  movie.opened = decoder.open(path.string());
  movie.error = decoder.lastError();
  if (!movie.opened)
    return movie;
  movie.info = decoder.info();
  std::vector<float> sound(8192 * 8);
  for (;;) {
    double pts = 0.0;
    auto image = decoder.readVideoFrame(&pts);
    if (!image)
      break;
    movie.times.push_back(pts);
    const uint8_t *middle =
        image->data() +
        (static_cast<size_t>(image->height() / 2) * image->width() +
         image->width() / 2) *
            4;
    movie.levels.push_back(middle[0]);
    movie.samples += decoder.readAudio(sound.data(), kSamplesPerFrame);
  }
  for (int got; (got = decoder.readAudio(sound.data(), 4096)) > 0;)
    movie.samples += got;
  return movie;
}

// When a movie's sound is first loud, in seconds; -1 where it never is.
double soundStart(const fs::path &path) {
  PhMediaDecoder decoder;
  if (!decoder.open(path.string(), false, true, 48000, 1))
    return -1.0;
  std::vector<float> chunk(4096);
  int64_t before = 0;
  for (int got; (got = decoder.readAudio(chunk.data(), 4096)) > 0;) {
    const auto end = chunk.begin() + got;
    const auto loud = std::find_if(chunk.begin(), end,
                                   [](float v) { return std::abs(v) > 0.2f; });
    if (loud != end)
      return double(before + (loud - chunk.begin())) / 48000.0;
    before += got;
  }
  return -1.0;
}

// The types of a file's outermost boxes, a space after each.
std::string topBoxes(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(in)), {});
  const auto number = [&](size_t at, int size) {
    uint64_t v = 0;
    for (int i = 0; i < size; ++i)
      v = v << 8 | static_cast<uint8_t>(bytes[at + i]);
    return v;
  };
  std::string types;
  for (size_t at = 0; at + 16 <= bytes.size();) {
    uint64_t size = number(at, 4);
    if (size == 1)
      size = number(at + 8, 8);
    if (size < 8)
      return types + "broken";
    types += bytes.substr(at + 4, 4) + " ";
    at += size;
  }
  return types;
}

class PhantomMovieFileTest : public ::testing::Test,
                             protected PhMovieFile::Host {
protected:
  void SetUp() override {
    const auto *info = ::testing::UnitTest::GetInstance()->current_test_info();
    _directory = fs::temp_directory_path() /
                 (std::string("phantom_movie_") + info->name());
    fs::remove_all(_directory);
    fs::create_directories(_directory);
  }
  void TearDown() override {
    // PH_MOVIE_TEST_KEEP leaves the files for another program to judge.
    if (std::getenv("PH_MOVIE_TEST_KEEP"))
      std::printf("kept %s\n", _directory.string().c_str());
    else
      fs::remove_all(_directory);
  }

  double now() const override { return _now; }

  static PhCanvasEncoder::Settings settings() {
    PhCanvasEncoder::Settings s;
    s.width = kWidth;
    s.height = kHeight;
    s.frameRate = kFps;
    s.bitrate = 2000000;
    s.keyframeInterval = 1.0;
    return s;
  }

  // Frame `index` of the timeline: a grey that brightens.
  void picture(PhCanvasEncoder &encoder, int index) {
    const bool hdr = encoder.settings().color.isHdr();
    std::vector<uint8_t> pixels(static_cast<size_t>(kWidth) * kHeight * 4);
    const uint32_t level = 40 + (index % 50) * 4;
    const uint32_t word =
        hdr ? (level * 4) | (level * 4) << 10 | (level * 4) << 20 | 3u << 30
            : level | level << 8 | level << 16 | 255u << 24;
    for (size_t at = 0; at < pixels.size(); at += 4)
      std::memcpy(&pixels[at], &word, 4);
    while (!encoder.takesFrame())
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_TRUE(encoder.sendVideo(pixels.data(), kWidth * 4, index / kFps))
        << encoder.lastError();
    _now = (index + 1) / kFps;
    // Four times as fast as it would come: the encoders run on threads of their
    // own, and one that is flooded hands its packets on out of step.
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
  }
  // The sound of one frame.
  void sound(PhCanvasEncoder &encoder, float volume = 0.3f) {
    std::vector<float> tone(kSamplesPerFrame * 2);
    for (int s = 0; s < kSamplesPerFrame; ++s, ++_sample)
      tone[s * 2] = tone[s * 2 + 1] =
          volume * static_cast<float>(std::sin(2 * 3.14159265 * 440 *
                                               double(_sample) / 48000.0));
    encoder.sendAudio(tone.data(), kSamplesPerFrame, 2, 48000);
  }

  // What a crash at this moment leaves of a file: what is on the disk once
  // every packet is out, not finished.
  fs::path cutOff(const PhMovieFile &file) {
    uint64_t size = 0;
    for (int same = 0; same < 10; ++same) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      if (file.written() != size)
        same = 0;
      size = file.written();
    }
    const fs::path cut = _directory / "cut.mp4";
    fs::copy_file(file.path(), cut);
    return cut;
  }

  fs::path _directory;
  double _now = 0.0;
  int64_t _sample = 0;
};

} // namespace

TEST_F(PhantomMovieFileTest, NamesAreFilledInAndSafe) {
  const PhDateTime when(2026, 1, 2, 3, 4, 5);
  const auto name = [&](const std::string &pattern, const std::string &asset) {
    return PhMovieFileOutputTarget::fileNameFor(pattern, asset, when);
  };
  EXPECT_EQ(name("{name} {date} {time}", "Stage"),
            "Stage 2026-01-02 03-04-05.mp4");
  EXPECT_EQ(name("", "Stage"), "Stage 2026-01-02 03-04-05.mp4");
  EXPECT_EQ(name("take.mp4", "Stage"), "take.mp4");
  EXPECT_EQ(name("../{name}", "a/b:c"), ".._a_b_c.mp4");
  EXPECT_EQ(name("{name}", "{date}"), "{date}.mp4");
  EXPECT_EQ(name("{name}", ""), "Recording.mp4");
}

TEST_F(PhantomMovieFileTest, ATakenNameGetsANumber) {
  const auto free = [&] {
    return PhMovieFileOutputTarget::freePath(_directory, "舞台.mp4")
        .filename()
        .u8string();
  };
  EXPECT_EQ(free(), u8"舞台.mp4");
  std::ofstream(_directory / fs::path(u8"舞台.mp4")) << "x";
  EXPECT_EQ(free(), u8"舞台-2.mp4");
  std::ofstream(_directory / fs::path(u8"舞台-2.mp4")) << "x";
  EXPECT_EQ(free(), u8"舞台-3.mp4");
}

TEST_F(PhantomMovieFileTest, FramesGoOnTheMoviesOwn) {
  using Target = PhMovieFileOutputTarget;
  // Jitter of up to most of a frame leaves a steady count.
  int64_t last = -1;
  for (int i = 0; i < 1000; ++i) {
    const double jitter = (i % 3 - 1) * 0.006;
    const auto frame = Target::frameAt(0.1 + i / 60.0 + jitter, 60.0, last);
    ASSERT_TRUE(frame) << i;
    EXPECT_EQ(*frame, 6 + i);
    last = *frame;
  }
  // A frame that never came leaves its place empty.
  EXPECT_EQ(Target::frameAt(1.0, 30.0, 27), 30);
  // Pictures at twice the rate: every other one, and never ahead of time.
  last = -1;
  int taken = 0;
  for (int i = 0; i < 600; ++i)
    if (const auto frame = Target::frameAt(i / 60.0, 30.0, last)) {
      last = *frame;
      ++taken;
      EXPECT_LE(last / 30.0, i / 60.0 + 1.5 / 30.0 + 1e-9);
    }
  EXPECT_NEAR(taken, 300, 2);
}

TEST_F(PhantomMovieFileTest, ARecordingPlaysBack) {
  PhMovieFile file(*this);
  std::string error;
  ASSERT_TRUE(file.open(_directory / "take.mp4", error)) << error;
  PhCanvasEncoder encoder(settings(), file);
  for (int i = kFirst; i < kFirst + 150; ++i) {
    picture(encoder, i);
    sound(encoder);
  }
  encoder.finish();
  EXPECT_NEAR(file.duration(), 5.0, 0.1);
  ASSERT_TRUE(file.close()) << file.error();
  EXPECT_EQ(file.written(), fs::file_size(file.path()));
  // Finished, it is an ordinary MP4: no fragment is to be seen.
  EXPECT_EQ(topBoxes(file.path()), "ftyp mdat moov ");

  const Movie movie = read(file.path());
  ASSERT_TRUE(movie.opened) << movie.error;
  EXPECT_EQ(movie.info.width, kWidth);
  EXPECT_NEAR(movie.info.duration, 5.0, 0.1) << "a player shows no length";
  ASSERT_EQ(movie.times.size(), 150u);
  for (size_t i = 0; i < movie.times.size(); ++i)
    EXPECT_NEAR(movie.times[i], double(i) / kFps, 0.002) << i;
  EXPECT_NEAR(double(movie.samples), 5.0 * 48000, 4800);
  // The pictures are the ones sent, in order.
  EXPECT_NEAR(movie.levels[0], 40 + (kFirst % 50) * 4, 8);
  EXPECT_NEAR(movie.levels[100], 40 + ((kFirst + 100) % 50) * 4, 8);
}

// Seeking is what an editor and a player's slider do.
TEST_F(PhantomMovieFileTest, ARecordingCanBeSoughtIn) {
  PhMovieFile file(*this);
  std::string error;
  ASSERT_TRUE(file.open(_directory / "take.mp4", error)) << error;
  PhCanvasEncoder encoder(settings(), file);
  for (int i = 0; i < 150; ++i) {
    picture(encoder, i);
    sound(encoder);
  }
  encoder.finish();
  ASSERT_TRUE(file.close()) << file.error();
  PhMediaDecoder decoder;
  ASSERT_TRUE(decoder.open(file.path().string())) << decoder.lastError();
  ASSERT_TRUE(decoder.seek(3.0)) << decoder.lastError();
  double pts = 0.0;
  ASSERT_TRUE(decoder.readVideoFrame(&pts));
  EXPECT_NEAR(pts, 3.0, 1.1);
}

// What a crash leaves: the file as it is, not finished. Everything up to a
// second or two before is there.
TEST_F(PhantomMovieFileTest, ACutOffRecordingPlaysUpToTheCut) {
  PhMovieFile file(*this);
  std::string error;
  ASSERT_TRUE(file.open(_directory / "take.mp4", error)) << error;
  PhCanvasEncoder encoder(settings(), file);
  for (int i = 0; i < 300; ++i) {
    picture(encoder, i);
    sound(encoder);
  }
  const fs::path cut = cutOff(file);
  EXPECT_EQ(topBoxes(cut).rfind("ftyp free moov moof mdat moof ", 0), 0u);
  const Movie whole = read(cut);
  ASSERT_TRUE(whole.opened) << whole.error;
  EXPECT_GE(whole.times.size(), 200u);
  EXPECT_GT(whole.samples, 6 * 48000);

  // And torn in the middle of a write.
  fs::resize_file(cut, fs::file_size(cut) * 6 / 10);
  const Movie torn = read(cut);
  ASSERT_TRUE(torn.opened) << torn.error;
  EXPECT_GE(torn.times.size(), 120u);
}

#ifndef _WIN32
// The disk goes away in the middle of a write: the system takes no more of the
// file than up to a size, and what is there of the fragment stays.
TEST_F(PhantomMovieFileTest, ARecordingTornInAWriteKeepsWhatIsBeforeIt) {
  struct NoMoreThan {
    explicit NoMoreThan(uint64_t bytes) {
      getrlimit(RLIMIT_FSIZE, &before);
      rlimit limit = before;
      limit.rlim_cur = static_cast<rlim_t>(bytes);
      setrlimit(RLIMIT_FSIZE, &limit);
    }
    ~NoMoreThan() {
      setrlimit(RLIMIT_FSIZE, &before);
      std::signal(SIGXFSZ, handler);
    }
    void (*handler)(int) = std::signal(SIGXFSZ, SIG_IGN);
    rlimit before{};
  };

  PhMovieFile file(*this);
  std::string error;
  ASSERT_TRUE(file.open(_directory / "take.mp4", error)) << error;
  PhCanvasEncoder encoder(settings(), file);
  for (int i = 0; i < 150; ++i) {
    picture(encoder, i);
    sound(encoder);
  }
  const fs::path cut = cutOff(file);
  const uint64_t size = fs::file_size(cut) + 3000;
  {
    const NoMoreThan limit(size);
    for (int i = 150; i < 240; ++i) {
      picture(encoder, i);
      sound(encoder);
    }
    encoder.finish();
    EXPECT_FALSE(file.close());
  }
  ASSERT_EQ(fs::file_size(file.path()), size) << "not torn";
  EXPECT_EQ(topBoxes(file.path()), topBoxes(cut) + "free ");
  const Movie whole = read(cut);
  const Movie torn = read(file.path());
  ASSERT_TRUE(torn.opened) << torn.error;
  EXPECT_GT(whole.samples, 3 * 48000);
  EXPECT_EQ(torn.samples, whole.samples);
  EXPECT_EQ(torn.times, whole.times);
  EXPECT_GE(soundStart(file.path()), 0.0);
}
#endif

// An encoder's priming is skipped, and nothing but it.
TEST_F(PhantomMovieFileTest, TheSoundIsWithItsPictures) {
  constexpr int kTone = 45;
  PhMovieFile file(*this);
  std::string error;
  ASSERT_TRUE(file.open(_directory / "take.mp4", error)) << error;
  PhCanvasEncoder encoder(settings(), file);
  for (int i = 0; i < 150; ++i) {
    picture(encoder, i);
    sound(encoder, i < kTone ? 0.0f : 0.3f);
  }
  const fs::path cut = cutOff(file);
  encoder.finish();
  ASSERT_TRUE(file.close()) << file.error();
  EXPECT_NEAR(soundStart(file.path()), kTone / kFps, 1.0 / kFps);
  EXPECT_NEAR(soundStart(cut), kTone / kFps, 1.0 / kFps) << "not finished";
}

// A canvas that stands still sends no frames. The sound goes on to the disk
// meanwhile, and the last picture is held for as long as it stood.
TEST_F(PhantomMovieFileTest, AStillPictureIsHeldAndItsSoundKept) {
  PhMovieFile file(*this);
  std::string error;
  ASSERT_TRUE(file.open(_directory / "take.mp4", error)) << error;
  PhCanvasEncoder encoder(settings(), file);
  for (int i = 0; i < 60; ++i) {
    picture(encoder, i);
    sound(encoder);
  }
  const uint64_t before = file.written();
  for (int i = 0; i < 180; ++i) { // six seconds
    sound(encoder);
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
  }
  for (int wait = 0; wait < 100 && file.written() == before; ++wait)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_GT(file.written(), before + 30000) << "the sound waited for a picture";
  for (int i = 240; i < 270; ++i) {
    picture(encoder, i);
    sound(encoder);
  }
  // Stopped two seconds after the last picture.
  _now = 11.0;
  encoder.finish();
  EXPECT_NEAR(file.duration(), 11.0, 0.05);
  ASSERT_TRUE(file.close()) << file.error();

  const Movie movie = read(file.path());
  ASSERT_TRUE(movie.opened) << movie.error;
  ASSERT_EQ(movie.times.size(), 90u);
  EXPECT_NEAR(movie.times[59], 59 / kFps, 0.002);
  EXPECT_NEAR(movie.times[60], 8.0, 0.002);
  EXPECT_NEAR(double(movie.samples), 9.0 * 48000, 4800);
  EXPECT_NEAR(movie.info.duration, 11.0, 0.1);
}

TEST_F(PhantomMovieFileTest, AnHdrRecordingIsHevc) {
  std::string why;
  if (!PhCanvasEncoder::canEncodeHdr(kWidth, kHeight, &why))
    GTEST_SKIP() << "no HEVC Main 10 encoder: " << why;
  PhMovieFile file(*this);
  std::string error;
  ASSERT_TRUE(file.open(_directory / "take.mp4", error)) << error;
  auto config = settings();
  config.color = {PhColorPrimaries::BT2020, PhColorTransfer::Pq};
  PhCanvasEncoder encoder(config, file);
  for (int i = 0; i < 90; ++i) {
    picture(encoder, i);
    sound(encoder);
  }
  encoder.finish();
  ASSERT_TRUE(file.close()) << file.error();
  std::ifstream in(file.path(), std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(in)), {});
  EXPECT_NE(bytes.find("hvc1"), std::string::npos);
  EXPECT_NE(bytes.find("colrnclx"), std::string::npos);
  const Movie movie = read(file.path());
  ASSERT_TRUE(movie.opened) << movie.error;
  EXPECT_EQ(movie.times.size(), 90u);
}

// Stopped before the encoder has given up its first packet.
TEST_F(PhantomMovieFileTest, AShortRecordingIsAFileToo) {
  PhMovieFile file(*this);
  std::string error;
  ASSERT_TRUE(file.open(_directory / "take.mp4", error)) << error;
  PhCanvasEncoder encoder(settings(), file);
  for (int i = 0; i < 3; ++i) {
    picture(encoder, i);
    sound(encoder);
  }
  encoder.finish();
  ASSERT_TRUE(file.close()) << file.error();
  const Movie movie = read(file.path());
  ASSERT_TRUE(movie.opened) << movie.error;
  EXPECT_EQ(movie.times.size(), 3u);
  EXPECT_GE(movie.samples, 3 * kSamplesPerFrame);
}

// Pictures as fast as they can be made, far faster than they are encoded. What
// waits is whole frames in memory, so there is an end to it, and every picture
// is either in the file or counted.
TEST_F(PhantomMovieFileTest, AnEncoderThatFallsBehindLeavesFramesOut) {
  constexpr int kPictures = 120;
  PhMovieFile file(*this);
  std::string error;
  ASSERT_TRUE(file.open(_directory / "take.mp4", error)) << error;
  auto config = settings();
  config.width = 1920;
  config.height = 1080;
  config.frameRate = 10.0;
  PhCanvasEncoder encoder(config, file);
  std::vector<uint8_t> pixels(size_t(1920) * 1080 * 4);
  size_t most = 0;
  for (int i = 0; i < kPictures; ++i) {
    for (size_t at = 0; at < pixels.size(); at += 64)
      pixels[at] = static_cast<uint8_t>(at * 31 + i * 7);
    ASSERT_TRUE(encoder.sendVideo(pixels.data(), 1920 * 4, i / 10.0))
        << encoder.lastError();
    most = std::max(most, encoder.waiting());
  }
  EXPECT_LE(most, encoder.mostWaiting());
  _now = kPictures / 10.0;
  encoder.finish();
  EXPECT_EQ(encoder.waiting(), 0u);
  ASSERT_TRUE(file.close()) << file.error();
  RecordProperty("leftOut", static_cast<int>(encoder.leftOut()));
  const Movie movie = read(file.path());
  ASSERT_TRUE(movie.opened) << movie.error;
  EXPECT_EQ(movie.times.size() + encoder.leftOut(), size_t(kPictures));
  // The one before a gap is held over it: the length stays that of the take.
  EXPECT_NEAR(movie.info.duration, kPictures / 10.0, 0.15);
}

// A player joins at a keyframe and a stream is cut at them, so they come by the
// clock however many frames are missing.
TEST_F(PhantomMovieFileTest, FramesLeftOutDoNotPutKeyframesOff) {
  struct Packets : PhCanvasEncoder::Sink {
    std::vector<std::pair<double, bool>> pictures;
    void configure(const PhCanvasEncoder::Config &) override {}
    void video(const PhMediaPacket &p) override {
      pictures.emplace_back(double(p.pts) / 90000.0, p.keyframe);
    }
    void audio(const PhMediaPacket &) override {}
  } packets;
  auto config = settings();
  config.width = 1920;
  config.height = 1080;
  config.keyframeInterval = 1.0;
  PhCanvasEncoder encoder(config, packets);
  std::vector<uint8_t> pixels(size_t(1920) * 1080 * 4);
  for (int i = 0; i < 300; ++i) {
    for (size_t at = 0; at < pixels.size(); at += 64)
      pixels[at] = static_cast<uint8_t>(at * 31 + i * 7);
    ASSERT_TRUE(encoder.sendVideo(pixels.data(), 1920 * 4, i / kFps));
  }
  encoder.finish();
  ASSERT_FALSE(packets.pictures.empty());
  EXPECT_TRUE(packets.pictures.front().second);
  double key = 0.0;
  for (const auto &[time, keyframe] : packets.pictures) {
    if (keyframe)
      key = time;
    EXPECT_LT(time - key, 1.0 + 0.5 / kFps) << time;
  }
}

// Emptying an encoder that is behind takes seconds. They are not recorded.
TEST_F(PhantomMovieFileTest, TheTimelineEndsWhereTheOutputWasClosed) {
  class Target : public PhEncodedOutputTarget, PhCanvasEncoder::Sink {
  public:
    using PhEncodedOutputTarget::PhEncodedOutputTarget;
    ~Target() override { close(); }
    std::string describe() const override { return "test"; }
    double time() const { return timeline(); }
    double ended = 0.0;

  private:
    bool openSink(std::string &) override { return true; }
    PhCanvasEncoder::Sink &sink() override { return *this; }
    void closeSink() override {
      std::this_thread::sleep_for(std::chrono::milliseconds(300));
      ended = timeline();
    }
    void configure(const PhCanvasEncoder::Config &) override {}
    void video(const PhMediaPacket &) override {}
    void audio(const PhMediaPacket &) override {}
  };
  Target target(settings());
  ASSERT_TRUE(target.open());
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const auto closing = std::chrono::steady_clock::now();
  const double before = target.time();
  EXPECT_GE(before, 0.05);
  target.close();
  const double took =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - closing)
          .count();
  EXPECT_GE(target.ended, before);
  EXPECT_LE(target.ended, before + took - 0.29);
  // And runs again for the next take.
  ASSERT_TRUE(target.open());
  EXPECT_LT(target.time(), before);
}

TEST_F(PhantomMovieFileTest, NoPictureLeavesNoFile) {
  PhMovieFile file(*this);
  std::string error;
  ASSERT_TRUE(file.open(_directory / "take.mp4", error)) << error;
  EXPECT_TRUE(fs::exists(_directory / "take.mp4")) << "the name is not taken";
  EXPECT_TRUE(file.close());
  EXPECT_FALSE(fs::exists(_directory / "take.mp4"));
}

TEST_F(PhantomMovieFileTest, AFullOrSlowDiskStopsTheWriter) {
  std::string error;
  PhMovieFileWriter full({1u << 20, UINT64_MAX / 2});
  ASSERT_TRUE(full.open(_directory / "full", error)) << error;
  full.write(std::vector<uint8_t>(1000));
  EXPECT_FALSE(full.close());
  EXPECT_EQ(full.error(), "the disk is full");
  EXPECT_EQ(full.written(), 0u);

  PhMovieFileWriter slow({1000, 0});
  ASSERT_TRUE(slow.open(_directory / "slow", error)) << error;
  EXPECT_FALSE(slow.write(std::vector<uint8_t>(1001)));
  EXPECT_FALSE(slow.write(std::vector<uint8_t>(1)));
  EXPECT_FALSE(slow.close());
  EXPECT_NE(slow.error().find("too slow"), std::string::npos);

  // Out of real time nothing is too slow: it waits, and all of it is there.
  PhMovieFileWriter patient({1000, 0, true});
  ASSERT_TRUE(patient.open(_directory / "patient", error)) << error;
  for (int i = 0; i < 50; ++i)
    EXPECT_TRUE(patient.write(std::vector<uint8_t>(900)));
  EXPECT_TRUE(patient.write(std::vector<uint8_t>(1001)));
  EXPECT_TRUE(patient.close()) << patient.error();
  EXPECT_EQ(patient.written(), 50u * 900 + 1001);
}

TEST_F(PhantomMovieFileTest, ARenderedShowIsAMovieWithEveryFrame) {
  PhMovieFormat format;
  format.width = kWidth;
  format.height = kHeight;
  format.frameRate = {30, 1};
  std::string error;
  auto writer =
      PhMp4MovieCodec().create(_directory / "show.mp4", format, error);
  ASSERT_NE(writer, nullptr) << error;
  // As fast as they can be made, which is faster than an encoder takes them.
  std::vector<uint8_t> pixels(static_cast<size_t>(kWidth) * kHeight * 4, 255);
  const std::vector<float> sound(size_t(kSamplesPerFrame) * 2, 0.1f);
  for (int i = 0; i < 300; ++i) {
    for (size_t p = 0; p < pixels.size(); ++p)
      if (p % 4 != 3)
        pixels[p] = static_cast<uint8_t>(40 + (i % 50) * 4);
    ASSERT_TRUE(writer->writeFrame(pixels.data())) << writer->error();
    ASSERT_TRUE(writer->writeSound(sound.data(), kSamplesPerFrame));
  }
  ASSERT_TRUE(writer->finish()) << writer->error();
  const Movie movie = read(_directory / "show.mp4");
  ASSERT_TRUE(movie.opened) << movie.error;
  ASSERT_EQ(movie.times.size(), 300u);
  EXPECT_NEAR(movie.info.duration, 10.0, 0.05);
  for (size_t i = 0; i < movie.levels.size(); ++i)
    EXPECT_NEAR(movie.levels[i], 40 + int(i % 50) * 4, 10) << i;

  format.width = 321;
  EXPECT_FALSE(PhMp4MovieCodec().accept(_directory / "odd.mp4", format, error));
  EXPECT_NE(error.find("even"), std::string::npos) << error;

  format.width = 320;
  format.alpha = true;
  error.clear();
  EXPECT_FALSE(
      PhMp4MovieCodec().accept(_directory / "logo.mp4", format, error));
  EXPECT_NE(error.find("see-through"), std::string::npos) << error;
}

// ── Through a scene ────────────────────────────────────────────────────────

// The whole of it: a canvas with an Output on a Movie File Output, enabled and
// disabled, twice.
TEST_F(PhantomMovieFileTest, AnOutputRecordsItsCanvas) {
  if (!PhEngine::instance().initialize())
    GTEST_SKIP() << "engine init failed";
  bool rendered = true;
  {
    auto &engine = PhEngine::instance();
    auto *outputs = engine.findSubsystem<PhOutputServer>();
    auto *scenes = engine.findSubsystem<PhSceneServer>();
    auto *resources = engine.findSubsystem<PhResourceServer>();
    auto *bindings = PhSettingsServer::section<PhOutputBindings>();
    ASSERT_TRUE(outputs && scenes && resources && bindings);
    bindings->outputEnabled = true;

    auto device = resources->create<PhMovieFileOutputResource>("devices/rec");
    ASSERT_NE(device, nullptr);
    device->setName("Stage");
    device->setSaveDirectory((_directory / "new" / "folder").string());
    device->setFileName("{name}");
    device->setResolution({kWidth, kHeight});

    auto scene = std::make_shared<PhSceneComposite>();
    ASSERT_TRUE(scenes->registerScene("scenes/show.scene", scene));
    auto *node = scene->rootLayer()->addChild(std::make_unique<PhLayer>("C"));
    node->setSize({1280.0f, 960.0f});
    auto canvas = std::make_shared<PhCanvasLayerComponent>();
    node->addComponent(canvas);
    auto output = std::make_shared<PhOutputLayerComponent>();
    output->setTarget(device);
    node->addComponent(output);
    auto runtime =
        scenes->findRuntimeForSceneId(scenes->getSceneId("scenes/show.scene"));
    ASSERT_NE(runtime, nullptr);

    // Pictures that change, for `seconds`, the way a scene steps.
    int step = 0;
    const auto run = [&](double seconds) {
      const auto start = std::chrono::steady_clock::now();
      auto next = start;
      while (std::chrono::steady_clock::now() - start <
             std::chrono::duration<double>(seconds)) {
        const float level = 0.2f + 0.01f * float(step++ % 60);
        ASSERT_TRUE(runtime->runTaskSync([&](PhScene &) {
          canvas->setBackgroundColor(PhColor(level, level, level, 1.0f));
        }));
        runtime->update();
        outputs->present();
        next += std::chrono::milliseconds(33);
        std::this_thread::sleep_until(next);
      }
    };
    const auto enable = [&](bool on) {
      ASSERT_TRUE(runtime->runTaskSync(
          [&](PhScene &) { output->setOutputEnabled(on); }));
      runtime->update();
      outputs->present();
    };

    run(0.2);
    EXPECT_EQ(outputs->outputCount(), 0u);
    EXPECT_EQ(device->status().severity, PhSeverity::Info);

    enable(true);
    run(3.0);
    ASSERT_EQ(outputs->outputCount(), 1u);
    const PhDiagnostic during = device->status();
    enable(false);
    ASSERT_EQ(outputs->outputCount(), 0u);

    const fs::path folder = _directory / "new" / "folder";
    if (device->lastFile().empty()) {
      rendered = false;
    } else {
      EXPECT_NE(during.message.find("Recording"), std::string::npos)
          << during.message;
      EXPECT_NE(device->status().message.find("Wrote Stage.mp4"),
                std::string::npos)
          << device->status().message;
      const Movie movie = read(folder / "Stage.mp4");
      ASSERT_TRUE(movie.opened) << movie.error;
      EXPECT_EQ(movie.info.width, kWidth);
      EXPECT_NEAR(movie.info.duration, 3.0, 0.4);
      EXPECT_GT(movie.times.size(), 60u);
      ASSERT_FALSE(movie.times.empty());
      EXPECT_NEAR(movie.times.front(), 0.0, 0.002);
      EXPECT_NE(movie.levels.front(), movie.levels[20]);

      // Another take is another file.
      enable(true);
      run(1.0);
      enable(false);
      EXPECT_TRUE(fs::exists(folder / "Stage-2.mp4"));
      EXPECT_NE(device->lastFile().find("Stage-2.mp4"), std::string::npos);
    }

    outputs->clear();
    scenes->unregisterScene("scenes/show.scene");
    output->setTarget({});
    device.reset();
    resources->destroy("devices/rec");
    canvas.reset();
    output.reset();
    scene.reset();
    runtime.reset();
  }
  PhEngine::instance().finalize();
  if (!rendered)
    GTEST_SKIP() << "no frame was rendered (no GPU)";
}

// A movie with sound played in a scene that is rendered: each frame has the
// picture and the sound the movie has at that moment, however slowly it goes.
//
// ⚠️ The last one here: the show's clock stays driven to the end of the
// process, and the outputs of a scene stay closed with it (PhShowClock).
TEST_F(PhantomMovieFileTest, AMovieInARenderedShowKeepsItsFrames) {
  // Grey steps, and a tone that comes in with frame kTone.
  constexpr int kFrames = 90;
  constexpr int kTone = 45;
  {
    PhMovieFormat format;
    format.width = kWidth;
    format.height = kHeight;
    format.frameRate = {30, 1};
    std::string error;
    auto writer =
        PhMp4MovieCodec().create(_directory / "source.mp4", format, error);
    ASSERT_NE(writer, nullptr) << error;
    std::vector<uint8_t> pixels(static_cast<size_t>(kWidth) * kHeight * 4);
    std::vector<float> sound(size_t(kSamplesPerFrame) * 2);
    for (int i = 0; i < kFrames; ++i) {
      std::ranges::fill(pixels, static_cast<uint8_t>(40 + i * 2));
      for (int n = 0; n < kSamplesPerFrame * 2; ++n)
        sound[n] = i < kTone ? 0.0f : (n / 2 % 48 < 24 ? 0.4f : -0.4f);
      ASSERT_TRUE(writer->writeFrame(pixels.data())) << writer->error();
      ASSERT_TRUE(writer->writeSound(sound.data(), kSamplesPerFrame));
    }
    ASSERT_TRUE(writer->finish()) << writer->error();
  }

  PhEngineConfig config = PhEngineConfig::fromEnvironment();
  config.sceneThreads = false;
  if (!PhEngine::instance().initialize(config))
    GTEST_SKIP() << "engine init failed";
  PhDiagnostic result;
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  {
    auto movie = std::make_shared<PhMovieResource>();
    movie->setSourcePath((_directory / "source.mp4").string());
    auto scene = std::make_shared<PhSceneComposite>();
    ASSERT_TRUE(scenes.registerScene("scenes/show.scene", scene));
    auto *node = scene->rootLayer()->addChild(std::make_unique<PhLayer>("C"));
    node->setSize({float(kWidth), float(kHeight)});
    node->addComponent(std::make_shared<PhCanvasLayerComponent>());
    auto *layer = node->addChild(std::make_unique<PhLayer>("Movie"));
    layer->setSize({float(kWidth), float(kHeight)});
    auto player = std::make_shared<PhMediaPlayerLayerComponent>();
    player->setSource(PhRef<PhResource>(movie));
    player->setPlayOnStart(true);
    layer->addComponent(player);
    layer->addComponent(std::make_shared<PhRendererLayerComponent>());

    PhMovieRenderSettings settings;
    settings.scenes = {"scenes/show.scene"};
    settings.file = (_directory / "out.mp4").string();
    settings.frameRate = PhFrameRatio{30, 1};
    settings.duration = 2.5;
    result = phRenderMovie(settings, [](const PhMovieRenderProgress &p) {
      if (p.frame % 10 == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
      return true;
    });
    scenes.unregisterScene("scenes/show.scene");
  }
  PhEngine::instance().finalize();
  if (result.message.find("GPU") != std::string::npos)
    GTEST_SKIP() << result.message;
  ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;

  const Movie movie = read(_directory / "out.mp4");
  ASSERT_TRUE(movie.opened) << movie.error;
  ASSERT_EQ(movie.levels.size(), 75u);
  // Encoded twice, a step of grey is still told from the next but one.
  for (size_t i = 0; i < movie.levels.size(); ++i)
    EXPECT_NEAR(movie.levels[i], 40 + int(i) * 2, 3) << i;

  EXPECT_NEAR(soundStart(_directory / "out.mp4"), kTone / 30.0, 1.0 / 30.0);
}
