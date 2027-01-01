#include "output/PhVariations.hpp"

#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "output/PhContactSheet.hpp"
#include "output/PhThingBoxes.hpp"
#include "PhTestDirectories.hpp"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {
using Rows = std::vector<std::vector<std::string>>;

PhVariations of(std::vector<std::string> lines,
                PhVariationMix mix = PhVariationMix::Every, int count = 10,
                int seed = 1) {
  PhVariationSettings settings;
  settings.values = std::move(lines);
  settings.mix = mix;
  settings.count = count;
  settings.seed = seed;
  std::string error;
  auto made = phVariations(settings, error);
  EXPECT_EQ(error, "");
  return made;
}

std::string errorOf(std::vector<std::string> lines,
                    PhVariationMix mix = PhVariationMix::Every) {
  PhVariationSettings settings;
  settings.values = std::move(lines);
  settings.mix = mix;
  std::string error;
  EXPECT_TRUE(phVariations(settings, error).rows.empty());
  return error;
}
} // namespace

TEST(PhVariationsTest, ALineSaysItsValues) {
  EXPECT_EQ(of({"Lamp.intensity = 1, 3, 10"}).rows,
            (Rows{{"1"}, {"3"}, {"10"}}));
  EXPECT_EQ(of({"Lamp.intensity=1..10 x 4"}).rows,
            (Rows{{"1"}, {"4"}, {"7"}, {"10"}}));
  EXPECT_EQ(of({"a.b = 1..10x4, 20"}).rows,
            (Rows{{"1"}, {"4"}, {"7"}, {"10"}, {"20"}}));
  EXPECT_EQ(of({"a.b = 0..1 step 0.25"}).rows,
            (Rows{{"0"}, {"0.25"}, {"0.5"}, {"0.75"}, {"1"}}));
  EXPECT_EQ(of({"a.b = 1..-1 step 1"}).rows, (Rows{{"1"}, {"0"}, {"-1"}}));
  // Not hit to the last digit, and there for all that.
  EXPECT_EQ(of({"a.b = 0..0.3 step 0.1"}).rows.size(), 4u);
  EXPECT_EQ(of({"a.b = -2..2 x 1"}).rows, (Rows{{"-2"}}));
  EXPECT_EQ(of({"a.b = [1, 0, 0]..[0, 0, 1] x 3"}).rows,
            (Rows{{"[1, 0, 0]"}, {"[0.5, 0, 0.5]"}, {"[0, 0, 1]"}}));
  EXPECT_EQ(of({"a.b = [1, 2], [3, 4]"}).rows, (Rows{{"[1, 2]"}, {"[3, 4]"}}));
  EXPECT_EQ(of({R"(t.text = "Hello, you", Goodbye)"}).rows,
            (Rows{{R"("Hello, you")"}, {"Goodbye"}}));
  // A path has dots too, and a name in quotes may have an =.
  EXPECT_EQ(of({"a.file = ../red.png"}).rows, (Rows{{"../red.png"}}));
  EXPECT_EQ(of({R"("a=b".c = 1)"}).names,
            (std::vector<std::string>{R"("a=b".c)"}));
  EXPECT_TRUE(of({}).rows.empty());
  EXPECT_TRUE(of({"", "  "}).rows.empty());
}

TEST(PhVariationsTest, LinesGoTogetherAsTheyAreToldTo) {
  const auto every = of({"a.b = 1, 2", "c.d = x, y, z"});
  EXPECT_EQ(every.rows, (Rows{{"1", "x"},
                              {"1", "y"},
                              {"1", "z"},
                              {"2", "x"},
                              {"2", "y"},
                              {"2", "z"}}));
  EXPECT_EQ(every.across, 3);
  EXPECT_EQ(every.valuesOf(4)[1], (PhNamedValue{"c.d", "y"}));
  EXPECT_EQ(of({"a.b = 1, 2", "c.d = x, y"}, PhVariationMix::SideBySide).rows,
            (Rows{{"1", "x"}, {"2", "y"}}));
}

TEST(PhVariationsTest, ChanceIsTheSameAgain) {
  const std::vector<std::string> lines{"a.b = 1..10", "c.d = x, y",
                                       "e.f = [0, 0]..[1, 2]"};
  const auto random = PhVariationMix::Random;
  const auto some = of(lines, random, 50);
  ASSERT_EQ(some.rows.size(), 50u);
  std::set<std::string> numbers, letters;
  for (const auto &row : some.rows) {
    numbers.insert(row[0]);
    letters.insert(row[1]);
    EXPECT_GE(std::stod(row[0]), 1.0);
    EXPECT_LE(std::stod(row[0]), 10.0);
    EXPECT_EQ(row[2].front(), '[');
  }
  EXPECT_GT(numbers.size(), 40u);
  EXPECT_EQ(letters.size(), 2u);
  EXPECT_EQ(of(lines, random, 50).rows, some.rows);
  EXPECT_NE(of(lines, random, 50, 2).rows, some.rows);
  // More of them are those and others.
  auto more = of(lines, random, 60).rows;
  more.resize(50);
  EXPECT_EQ(more, some.rows);
}

TEST(PhVariationsTest, SaysWhatIsNotUnderstood) {
  EXPECT_NE(errorOf({"Lamp.intensity"}).find("write it as"), std::string::npos);
  EXPECT_NE(errorOf({"Lamp.intensity ="}), "");
  EXPECT_NE(errorOf({"a.b = 1..10"}).find("how many"), std::string::npos);
  EXPECT_NE(errorOf({"a.b = 1..10 by 3"}), "");
  EXPECT_NE(errorOf({"a.b = 1..10 x 2.5"}), "");
  EXPECT_NE(errorOf({"a.b = 1..10 step 0"}), "");
  EXPECT_NE(errorOf({"a.b = [1,2]..[1,2,3] x 3"}), "");
  EXPECT_NE(errorOf({"a.b = 1, 2", "a.b = 3"}).find("twice"),
            std::string::npos);
  EXPECT_NE(errorOf({"a.b = 1, 2", "c.d = 1"}, PhVariationMix::SideBySide)
                .find("as many"),
            std::string::npos);
  EXPECT_NE(errorOf({"a.b = 0..1 x 100", "c.d = 0..1 x 100"}).find("1000"),
            std::string::npos);
  EXPECT_NE(errorOf({"a.b = 0..1 step 0.0000001"}), "");
}

TEST(PhVariationsTest, FilesGoIntoAFolderOfTheirName) {
  const PhVariationFiles movies("renders/Room.mp4");
  EXPECT_EQ(movies.movie(0),
            std::filesystem::path("renders/Room/Room_001.mp4"));
  EXPECT_EQ(movies.table(),
            std::filesystem::path("renders/Room/Room_values.csv"));
  // Pictures have one already.
  const PhVariationFiles pictures("renders/Room/Room.####.png");
  EXPECT_EQ(pictures.movie(11),
            std::filesystem::path("renders/Room/Room_012.####.png"));
  EXPECT_EQ(pictures.overview(),
            std::filesystem::path("renders/Room/Room_overview.png"));
}

TEST(PhVariationsTest, TheSheetShowsEachWithItsWords) {
  const auto picture = [](uint8_t red) {
    auto image = std::make_shared<PhImage>(1600, 800, PhPixelFormat::RGBA8);
    image->fill(red, 0, 0, 255);
    return image;
  };
  const auto sheet = phContactSheet({{picture(200), "1", {"Lamp.x = 1"}},
                                     {nullptr, "2", {"Lamp.x = 2"}},
                                     {picture(100), "3", {"ランプ.x = 3"}}},
                                    2);
  ASSERT_NE(sheet, nullptr);
  EXPECT_EQ(sheet->width(), 2 * 400 + 3 * 12);
  const auto at = [&](int x, int y) {
    return static_cast<int>(
        sheet->data()[(static_cast<size_t>(y) * sheet->width() + x) * 4]);
  };
  EXPECT_EQ(at(200, 100), 200);
  EXPECT_LT(at(600, 100), 60); // there is none
  EXPECT_EQ(at(200, sheet->height() - 150), 100);
  EXPECT_EQ(phContactSheet({}), nullptr);
  // A thousand still fit.
  const auto many = phContactSheet(
      std::vector<PhContactPicture>(1000, {picture(200), "n", {"a = 1"}}));
  ASSERT_NE(many, nullptr);
  EXPECT_LE(many->width(), 8192);
  EXPECT_LE(many->height(), 8192);
}

TEST(PhVariationsTest, BoxesAreAroundWhatIsSeen) {
  constexpr int kWidth = 8, kHeight = 4, kSlots = PhMoviePasses::MostThings;
  std::vector<PhMoviePasses::Share> shares(kWidth * kHeight * kSlots);
  const auto put = [&](int x, int y, uint16_t thing, uint16_t samples) {
    shares[static_cast<size_t>((y * kWidth + x) * kSlots)] = {thing, samples};
  };
  for (int x = 2; x < 5; ++x)
    for (int y = 1; y < 3; ++y)
      put(x, y, 2, 4);
  put(7, 3, 2, 1); // a quarter of it is not enough
  const std::vector<std::string> names{"Floor", "Ball"};
  PhMoviePasses passes;
  passes.shares = shares.data();
  passes.names = &names;
  passes.samples = 4;
  PhThingBoxes boxes;
  boxes.add("a.0000.png", 0, kWidth, kHeight, passes);
  boxes.add("a.0001.png", 1, kWidth, kHeight, passes);
  const auto file = PhThingBoxes::fileFor(phTestFile("a.####.png"));
  EXPECT_EQ(file.filename(), "a_boxes.json");
  ASSERT_EQ(boxes.write(file), "");
  std::ifstream in(file);
  const auto read =
      PhArchive::fromJson(std::string(std::istreambuf_iterator<char>(in), {}));
  EXPECT_EQ(read["images"].size(), 2u);
  EXPECT_EQ(read["images"][1]["file_name"].asString(), "a.0001.png");
  ASSERT_EQ(read["annotations"].size(), 2u);
  const auto &box = read["annotations"][0]["bbox"];
  EXPECT_EQ(box[0].asInt(), 2);
  EXPECT_EQ(box[1].asInt(), 1);
  EXPECT_EQ(box[2].asInt(), 3);
  EXPECT_EQ(box[3].asInt(), 2);
  EXPECT_EQ(read["annotations"][0]["area"].asInt(), 6);
  ASSERT_EQ(read["categories"].size(), 1u);
  EXPECT_EQ(read["categories"][0]["name"].asString(), "Ball");
}
