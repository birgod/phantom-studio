#include "PhEditor.hpp"
#include "common/PhFontChoices.hpp"
#include <PhEngine.hpp>
#include <os/PhFilePath.hpp>

#include <QFontDatabase>
#include <QGuiApplication>
#include <QRawFont>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <utility>

#include <gtest/gtest.h>

// A font installed while the editor runs is among those a field that takes one
// offers. fontconfig is given a folder of its own, before it starts; Qt goes by
// the computer's and has never heard of the font, which is one of those under
// another name.
namespace {
namespace fs = std::filesystem;

const fs::path &place() {
  static const fs::path dir = [] {
    std::random_device random;
    return fs::temp_directory_path() /
           ("ph-font-choices-" + std::to_string(random()));
  }();
  return dir;
}
fs::path installed() { return place() / "fonts"; }

// Of those that come with the systems: a file and the family in it.
std::pair<fs::path, std::string> sample() {
  for (const auto &[file, family] :
       {std::pair("C:/Windows/Fonts/times.ttf", "Times New Roman"),
        std::pair("/System/Library/Fonts/Supplemental/Times New Roman.ttf",
                  "Times New Roman"),
        std::pair("/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
                  "DejaVu Serif")})
    if (fs::exists(file))
      return {file, family};
  return {};
}

// The font with another name as long as the one it has, which it says in the
// letters of Windows and in those of the Mac.
void installAs(const std::string &name) {
  const auto [file, family] = sample();
  std::ifstream in(file, std::ios::binary);
  std::string bytes{std::istreambuf_iterator<char>(in), {}};
  const auto wide = [](const std::string &text) {
    std::string out;
    for (const char c : text)
      out += '\0', out += c;
    return out;
  };
  for (const auto &[from, to] :
       {std::pair(family, name), std::pair(wide(family), wide(name))})
    for (size_t at = 0; (at = bytes.find(from, at)) != std::string::npos;)
      bytes.replace(at, from.size(), to);
  std::ofstream(installed() / (name + ".ttf"), std::ios::binary) << bytes;
}

QStringList offered() {
  QVariantList fonts;
  // As the form asks for them.
  QMetaObject::invokeMethod(&PhEditor::instance(), "systemFonts",
                            Q_RETURN_ARG(QVariantList, fonts));
  QStringList names;
  for (const QVariant &font : fonts)
    names << font.toMap()["family"].toString();
  return names;
}

} // namespace

TEST(PhInstalledFontChoicesTest, OneInstalledMeanwhileIsOfferedAndShown) {
  if (sample().second.empty())
    GTEST_SKIP() << "none of the fonts this goes by on this computer";
  ASSERT_TRUE(PhEngine::instance().initialize());
  PhEditor::attachEngine(&PhEngine::instance());
  const std::string family = sample().second;
  const std::string name(family.rbegin(), family.rend());
  const QString shown = QString::fromStdString(name);

  EXPECT_FALSE(offered().contains(shown));
  EXPECT_FALSE(QFontDatabase::families().contains(shown));
  installAs(name);
  EXPECT_TRUE(offered().contains(shown));
  EXPECT_TRUE(QFontDatabase::families().contains(shown));
  EXPECT_EQ(QRawFont::fromFont(QFont(shown)).familyName(), shown)
      << "a sample is in the font itself";

  // Nothing holds the file: it can be uninstalled.
  std::error_code ec;
  EXPECT_TRUE(fs::remove(installed() / (name + ".ttf"), ec)) << ec.message();
  EXPECT_FALSE(offered().contains(shown));
  PhEngine::instance().finalize();
}

int main(int argc, char **argv) {
  fs::create_directories(installed());
  const fs::path config = place() / "fonts.conf";
  std::ofstream(config) << "<?xml version=\"1.0\"?><fontconfig><dir>"
                        << PhFilePath::toUtf8(installed()) << "</dir><cachedir>"
                        << PhFilePath::toUtf8(place() / "cache")
                        << "</cachedir></fontconfig>";
  qputenv("FONTCONFIG_FILE", PhFilePath::toUtf8(config).c_str());
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QGuiApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  const int result = RUN_ALL_TESTS();
  std::error_code ec;
  fs::remove_all(place(), ec);
  return result;
}
