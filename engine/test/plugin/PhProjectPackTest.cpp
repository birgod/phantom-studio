// An exported project in one file: what goes into it, and that whoever reads
// or writes through PhFile finds a project as before.

#include <asset/PhAsset.hpp>
#include <codec/3d/PhCookedModel.hpp>
#include <codec/PhCodecs.hpp>
#include <codec/image/PhCookedPicture.hpp>
#include <core/PhImage.hpp>
#include <os/PhAtomicFile.hpp>
#include <os/PhFile.hpp>
#include <os/PhFileMounts.hpp>
#include <os/PhFilePack.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhPackKey.hpp>
#include <plugin/PhProjectPack.hpp>
#include <serialization/PhArchiveFile.hpp>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "../PhTestDirectories.hpp"
#include <gtest/gtest.h>

namespace {
namespace fs = std::filesystem;

std::vector<uint8_t> bytesOf(const std::string &text) {
  return {text.begin(), text.end()};
}

// A folder of the running test's own.
class PhProjectPackTest : public ::testing::Test {
protected:
  void SetUp() override {
    root = phTestFile("x").parent_path() /
           ::testing::UnitTest::GetInstance()->current_test_info()->name();
    fs::remove_all(root);
    fs::create_directories(root);
  }
  void TearDown() override {
    PhFileMounts::clear();
    PhFilePath::setProjectRoot({});
    PhFilePath::setAssetsRoot({});
  }

  void write(const std::string &name, const std::string &text) const {
    const fs::path file = root / PhFilePath::fromUtf8(name);
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
  }
  std::string onDisk(const std::string &name) const {
    std::ifstream in(root / PhFilePath::fromUtf8(name), std::ios::binary);
    return {std::istreambuf_iterator<char>(in),
            std::istreambuf_iterator<char>()};
  }
  // An asset that is read from `source`, with more lines on it.
  void asset(const std::string &name, const std::string &type,
             const std::string &source, const std::string &more = {}) const {
    write("project/assets/" + name + ".asset",
          "id = \"" + name + "\"\nmode = \"Copy\"\noriginalName = \"" + name +
              "\"\nsource = \"assets://" + source + "\"\ntype = \"" + type +
              "\"\n" + more);
  }
  void picture(const std::string &source, int side = 8) const {
    PhImage image(side, side, PhPixelFormat::RGB8);
    image.fill(uint8_t{90}, uint8_t{120}, uint8_t{230});
    const fs::path file = root / "project" / "assets" / source;
    fs::create_directories(file.parent_path());
    ASSERT_TRUE(PhWriteImage(PhFilePath::toUtf8(file), image));
  }
  // The files of the pack of project/, which it was moved to.
  std::shared_ptr<const PhFilePack> pack(PhPackedProject &made,
                                         bool compressesPictures = true) const {
    made = phPackProject(root / "project", root / "project" / "assets",
                         root / "project.phpack", nullptr, compressesPictures);
    EXPECT_EQ(made.error, "");
    std::string error;
    auto packed = PhFilePack::open(root / "project.phpack", &error);
    EXPECT_NE(packed, nullptr) << error;
    return packed;
  }
  static std::string read(const std::string &path) {
    PhFile file(path);
    return file.open(PhFile::ReadOnly) ? file.readAll() : "(none)";
  }
  // project/ as pack plus folder, what is written to it in written/.
  void mount(const std::vector<std::pair<std::string, std::string>> &files) {
    PhFilePackWriter writer(root / "project.phpack");
    for (const auto &[name, text] : files)
      ASSERT_TRUE(writer.add(name, bytesOf(text))) << writer.error();
    ASSERT_TRUE(writer.finish()) << writer.error();
    std::string error;
    auto pack = PhFilePack::open(root / "project.phpack", &error);
    ASSERT_NE(pack, nullptr) << error;
    PhFileMounts::mount(root / "project", pack, root / "written");
    PhFilePath::setProjectRoot(root / "project");
    PhFilePath::setAssetsRoot(root / "project" / "assets");
  }

  fs::path root;
};
} // namespace

TEST_F(PhProjectPackTest, APackHasItsFilesAsTheyWere) {
  std::vector<uint8_t> noise(700'001);
  uint32_t state = 1;
  for (uint8_t &byte : noise)
    byte = static_cast<uint8_t>((state = state * 1664525 + 1013904223) >> 24);
  const std::string plain(1'000'000, 'a');
  const fs::path file = root / "動き.phpack";
  {
    PhFilePackWriter writer(file);
    EXPECT_TRUE(writer.add("noise.bin", noise));
    EXPECT_TRUE(writer.add("assets/絵/plain.txt", bytesOf(plain)));
    EXPECT_TRUE(writer.add("empty", std::vector<uint8_t>{}));
    EXPECT_FALSE(fs::exists(file)); // not before it is whole
    ASSERT_TRUE(writer.finish()) << writer.error();
  }
  // What compresses is, what does not takes no more than it is.
  EXPECT_LT(fs::file_size(file), noise.size() + 2000);
  std::string error;
  const auto pack = PhFilePack::open(file, &error);
  ASSERT_NE(pack, nullptr) << error;
  EXPECT_EQ(pack->files(), (std::vector<std::string>{"assets/絵/plain.txt",
                                                     "empty", "noise.bin"}));
  EXPECT_EQ(pack->read("noise.bin"), noise);
  EXPECT_EQ(pack->read("assets/絵/plain.txt"), bytesOf(plain));
  EXPECT_EQ(pack->size("assets/絵/plain.txt"), plain.size());
  EXPECT_TRUE(pack->has("empty"));
  EXPECT_EQ(pack->read("empty"), std::vector<uint8_t>{});
  EXPECT_TRUE(pack->isFolder("assets/絵"));
  EXPECT_FALSE(pack->has("assets"));
  EXPECT_FALSE(pack->read("assets/none").has_value());
#ifdef _WIN32
  EXPECT_TRUE(pack->has("NOISE.bin"));
#endif

  // Loads run side by side.
  std::atomic<int> wrong = 0;
  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i)
    readers.emplace_back([&] {
      for (int n = 0; n < 20; ++n)
        if (pack->read("noise.bin") != noise)
          ++wrong;
    });
  for (std::thread &reader : readers)
    reader.join();
  EXPECT_EQ(wrong, 0);
}

TEST_F(PhProjectPackTest, ADamagedPackIsToldAndNotRead) {
  {
    PhFilePackWriter writer(root / "a.phpack");
    ASSERT_TRUE(writer.add("text", bytesOf(std::string(5000, 'x') + "end")));
    EXPECT_FALSE(writer.add("../out", bytesOf("x")));
    EXPECT_FALSE(writer.finish());
  }
  EXPECT_TRUE(fs::is_empty(root)); // nor anything left of the one that failed
  {
    PhFilePackWriter writer(root / "a.phpack");
    ASSERT_TRUE(writer.add("text", bytesOf(std::string(5000, 'x') + "end")));
    ASSERT_TRUE(writer.finish());
  }
  const std::string whole = onDisk("a.phpack");
  std::string error;
  for (const size_t length : {size_t(0), size_t(10), whole.size() - 1}) {
    write("b.phpack", whole.substr(0, length));
    EXPECT_EQ(PhFilePack::open(root / "b.phpack", &error), nullptr) << length;
    EXPECT_NE(error.find("b.phpack"), std::string::npos) << error;
  }
  // Any one byte of it wrong: it is not opened, or the file is not read, or
  // the byte said nothing. Never something else than it was.
  for (size_t at = 0; at < whole.size(); ++at) {
    std::string torn = whole;
    torn[at] = static_cast<char>(torn[at] ^ 0x41);
    write("b.phpack", torn);
    if (const auto pack = PhFilePack::open(root / "b.phpack"))
      if (const auto text = pack->read("text"))
        EXPECT_EQ(*text, bytesOf(std::string(5000, 'x') + "end")) << at;
  }
}

TEST_F(PhProjectPackTest, AnEncryptedPackOpensWithItsKeyOnly) {
  std::vector<uint8_t> noise(600'001);
  uint32_t state = 1;
  for (uint8_t &byte : noise)
    byte = static_cast<uint8_t>((state = state * 1664525 + 1013904223) >> 24);
  const auto key = PhPackKey::make();
  const auto other = PhPackKey::make();
  ASSERT_TRUE(key && other);
  EXPECT_NE(*key, *other);
  const auto pack = [&](const char *name, const PhPackKey *with) {
    PhFilePackWriter writer(root / name, with);
    EXPECT_TRUE(writer.add("noise.bin", noise));
    EXPECT_TRUE(writer.add("secret name.txt", bytesOf("a secret text")));
    EXPECT_TRUE(writer.add("empty", std::vector<uint8_t>{}));
    EXPECT_TRUE(writer.finish()) << writer.error();
    return onDisk(name);
  };
  const std::string plain = pack("plain.phpack", nullptr);
  const std::string hidden = pack("hidden.phpack", &*key);
  EXPECT_FALSE(PhFilePack::isEncrypted(root / "plain.phpack"));
  EXPECT_TRUE(PhFilePack::isEncrypted(root / "hidden.phpack"));
  EXPECT_FALSE(PhFilePack::isEncrypted(root / "none.phpack"));

  // Neither what is in it nor what that is called; noise has a part of itself
  // to look for.
  const std::string part(noise.begin() + 300'000, noise.begin() + 300'016);
  EXPECT_NE(plain.find(part), std::string::npos);
  EXPECT_NE(plain.find("a secret text"), std::string::npos);
  EXPECT_EQ(hidden.find(part), std::string::npos);
  EXPECT_EQ(hidden.find("secret"), std::string::npos);
  // The same key again hides the same differently.
  const std::string again = pack("again.phpack", &*key);
  ASSERT_EQ(again.size(), hidden.size());
  EXPECT_NE(again.substr(56, 1000), hidden.substr(56, 1000));

  std::string error;
  const auto open = [&](const char *name, const PhPackKey *with) {
    return PhFilePack::open(root / name, &error, with);
  };
  const auto opened = open("hidden.phpack", &*key);
  ASSERT_NE(opened, nullptr) << error;
  EXPECT_EQ(opened->read("noise.bin"), noise);
  EXPECT_EQ(opened->read("secret name.txt"), bytesOf("a secret text"));
  EXPECT_EQ(opened->read("empty"), std::vector<uint8_t>{});
  EXPECT_NE(open("again.phpack", &*key), nullptr) << error;
  // One that needs none does not mind.
  EXPECT_NE(open("plain.phpack", &*key), nullptr) << error;

  EXPECT_EQ(open("hidden.phpack", nullptr), nullptr);
  EXPECT_NE(error.find("its key is not here"), std::string::npos) << error;
  EXPECT_EQ(open("hidden.phpack", &*other), nullptr);
  EXPECT_NE(error.find("this key"), std::string::npos) << error;
}

TEST_F(PhProjectPackTest, NothingInAnEncryptedPackCanBeChanged) {
  const auto key = PhPackKey::make();
  ASSERT_TRUE(key);
  {
    PhFilePackWriter writer(root / "a.phpack", &*key);
    ASSERT_TRUE(writer.add("text", bytesOf(std::string(5000, 'x') + "end")));
    ASSERT_TRUE(writer.finish()) << writer.error();
  }
  const std::string whole = onDisk("a.phpack");
  for (size_t at = 0; at < whole.size(); ++at) {
    std::string torn = whole;
    torn[at] = static_cast<char>(torn[at] ^ 1);
    write("b.phpack", torn);
    if (const auto pack = PhFilePack::open(root / "b.phpack", nullptr, &*key))
      EXPECT_FALSE(pack->read("text")) << at;
  }
}

TEST_F(PhProjectPackTest, APackedProjectIsReadLikeAnyOther) {
  write("project/assets/movie.mp4", "movie");
  mount({{"phantom.toml", "[phantom]\r\nname = \"Show\"\r\n"},
         {"assets/a.txt", "one\r\ntwo\r\n"},
         {"assets/sub/b.txt", "b"}});
  EXPECT_EQ(read("assets://a.txt"), "one\r\ntwo\r\n");
  EXPECT_EQ(read("assets://movie.mp4"), "movie");
  EXPECT_EQ(read(PhFilePath::toUtf8(root / "project" / "assets" / "sub" / ".." /
                                    "a.txt")),
            "one\r\ntwo\r\n");
  EXPECT_TRUE(PhFile::exists("assets://sub"));
  EXPECT_TRUE(PhFile::isDirectory("assets://sub"));
  EXPECT_TRUE(PhFile::isDirectory("project://"));
  EXPECT_FALSE(PhFile::isFile("assets://sub"));
  EXPECT_TRUE(PhFile::isFile("assets://sub/b.txt"));
  EXPECT_FALSE(PhFile::exists("assets://c.txt"));
  EXPECT_EQ(PhFile::size("assets://a.txt"), 10u);
  EXPECT_EQ(read("assets://c.txt"), "(none)");

  PhFile file("assets://a.txt");
  ASSERT_TRUE(file.open(PhFile::ReadOnly | PhFile::Text));
  EXPECT_EQ(file.readAll(), "one\ntwo\n");
  ASSERT_TRUE(file.open(PhFile::ReadOnly));
  uint8_t three[3];
  EXPECT_TRUE(file.seek(5));
  EXPECT_EQ(file.read(three, 3), 3u);
  EXPECT_EQ(std::string(three, three + 3), "two");
  EXPECT_FALSE(file.atEnd());
  PhFile moved = std::move(file);
  EXPECT_EQ(moved.position(), 8u);
  EXPECT_EQ(moved.read(three, 3), 2u);
  EXPECT_TRUE(moved.atEnd());

  auto found = PhFile::list("assets://");
  std::vector<std::string> names;
  for (const std::string &each : found)
    names.push_back(PhFilePath::shorten(each));
  std::ranges::sort(names);
  EXPECT_EQ(names,
            (std::vector<std::string>{"assets://a.txt", "assets://movie.mp4",
                                      "assets://sub/b.txt"}));

  const auto project =
      PhArchiveFile::read("project://phantom.toml", PhArchive::Format::TOML);
  ASSERT_TRUE(project && project->find("phantom"));
  EXPECT_EQ(project->find("phantom")->value("name", ""), "Show");
}

TEST_F(PhProjectPackTest, WhatIsWrittenLeavesItAsItWasShipped) {
  write("project/assets/loose.txt", "loose");
  mount({{"settings.toml", "a = 1\n"}, {"assets/a.txt", "one"}});
  ASSERT_TRUE(phWriteFileAtomically("project://settings.toml", "a = 2\n"));
  EXPECT_EQ(read("project://settings.toml"), "a = 2\n");
  EXPECT_EQ(onDisk("written/settings.toml"), "a = 2\n");
  {
    // Added to: what was there comes first.
    PhFile file("assets://a.txt");
    ASSERT_TRUE(file.open(PhFile::WriteOnly | PhFile::Append));
    EXPECT_TRUE(file.write("+"));
  }
  EXPECT_EQ(read("assets://a.txt"), "one+");
  {
    PhFile file("assets://loose.txt");
    ASSERT_TRUE(file.open(PhFile::WriteOnly | PhFile::Truncate));
    EXPECT_TRUE(file.write("mine"));
  }
  EXPECT_EQ(read("assets://loose.txt"), "mine");
  EXPECT_EQ(onDisk("project/assets/loose.txt"), "loose");
  {
    PhFile file("assets://new/file.txt");
    ASSERT_TRUE(file.open(PhFile::WriteOnly));
    EXPECT_TRUE(file.write("new"));
  }
  // For whoever opens paths by themselves.
  EXPECT_EQ(PhFilePath::resolve("assets://new/file.txt"),
            (root / "written/assets/new/file.txt").lexically_normal());
  EXPECT_EQ(PhFilePath::shorten(PhFilePath::resolveString("assets://a.txt")),
            "assets://a.txt");
  EXPECT_EQ(PhFile::list("assets://").size(), 3u);
  EXPECT_FALSE(fs::exists(root / "project" / "settings.toml"));

  // Copied and moved as in a folder, and removed is as shipped.
  EXPECT_TRUE(PhFile::copy("project://settings.toml", "assets://c.toml"));
  EXPECT_EQ(read("assets://c.toml"), "a = 2\n");
  EXPECT_TRUE(PhFile::remove("assets://a.txt"));
  EXPECT_EQ(read("assets://a.txt"), "one");
  EXPECT_TRUE(PhFile::copy("assets://a.txt", "assets://d.txt"));
  EXPECT_EQ(read("assets://d.txt"), "one");
}

// macOS keeps its temporary files behind one, and a person may keep theirs so.
TEST_F(PhProjectPackTest, WhatIsWrittenBehindALinkHasItsNameToo) {
  const fs::path whole = root;
  fs::create_directories(whole / "real" / "project" / "assets");
  std::error_code failed;
  fs::create_directory_symlink(whole / "real", whole / "link", failed);
  if (failed)
    GTEST_SKIP() << "No links here: " << failed.message();
  root = whole / "link";
  mount({{"assets/a.txt", "one"}});
  ASSERT_TRUE(phWriteFileAtomically("assets://a.txt", "two"));
  EXPECT_EQ(read("assets://a.txt"), "two");
  EXPECT_EQ(PhFilePath::shorten(PhFilePath::resolveString("assets://a.txt")),
            "assets://a.txt");
  root = whole;
}

TEST_F(PhProjectPackTest, OnlyWhatIsReadPackedIsPacked) {
  const auto asset = [&](const std::string &name, const std::string &type,
                         const std::string &source) {
    write("project/assets/" + name + ".asset",
          "id = \"" + name + "\"\nmode = \"Copy\"\noriginalName = \"" + name +
              "\"\nsource = \"assets://" + source + "\"\ntype = \"" + type +
              "\"\n");
    write("project/assets/" + source, "data of " + source);
  };
  write("project/phantom.toml", "[phantom]\nname = \"Show\"\n");
  write("project/settings.toml", "");
  write("project/.phantom/shaders/x/a.frag.dxil", "shader");
  asset("Main", "SceneComposite", "Main.scene");
  asset("Picture", "ImageTextureResource", "Picture.png");
  asset("Font", "FileFontResource", "Font.ttf");
  asset("Movie", "MovieResource", "Movie.mp4");
  asset("Script", "ScriptResource", "Script.py");
  asset("Model", "SceneContainer3dResource", "Model.gltf");
  asset("Sound", "AudioClipResource", "Sound.mp3");
  asset("Of Model", "ImageTextureResource", "Of Model.png");
  asset("Of Script", "ImageTextureResource", "Of Script.png");
  asset("Of Property", "ImageTextureResource", "Of Property.png");
  asset("Of Folder", "ImageTextureResource", "photos/1.png");
  asset("Unknown", "NoSuchResource", "Unknown.dat");
  write("project/assets/Model.gltf", "{\"uri\": \"Of%20Model.png\"}");
  write("project/assets/Script.py", "open(folder + '/of script.png')\n");
  write("project/assets/Main.scene",
        "a: assets://Of Property.png\nb: \"assets://photos/\"\nc: Picture\n");
  write("project/assets/notes.txt", "nobody's");

  const PhPackedProject made = phPackProject(
      root / "project", root / "project" / "assets", root / "project.phpack");
  EXPECT_EQ(made.error, "");
  EXPECT_EQ(made.loose,
            (std::vector<std::string>{
                "assets/Model.gltf", "assets/Movie.mp4", "assets/Of Model.png",
                "assets/Of Property.png", "assets/Of Script.png",
                "assets/Script.py", "assets/Sound.mp3", "assets/Unknown.dat",
                "assets/notes.txt", "assets/photos/1.png"}));
  const auto pack = PhFilePack::open(root / "project.phpack");
  ASSERT_NE(pack, nullptr);
  EXPECT_EQ(pack->files().size(), made.files);
  for (const char *name :
       {"phantom.toml", "settings.toml", ".phantom/shaders/x/a.frag.dxil",
        "assets/Main.asset", "assets/Main.scene", "assets/Picture.png",
        "assets/Font.ttf", "assets/Movie.asset"})
    EXPECT_TRUE(pack->has(name)) << name;
  EXPECT_FALSE(fs::exists(root / "project" / ".phantom"));
  EXPECT_FALSE(fs::exists(root / "project" / "phantom.toml"));
}

TEST_F(PhProjectPackTest, PicturesOfSurfacesAreMadeForTheGpu) {
  for (const char *name : {"Wall", "Bumps", "Rough", "Both", "Poster", "Nobody",
                           "Own", "Forced", "Log", "Pixels", "Script"})
    picture(std::string(name) + ".png");
  asset("Wall", "ImageTextureResource", "Wall.png");
  asset("Bumps", "ImageTextureResource", "Bumps.png");
  asset("Rough", "ImageTextureResource", "Rough.png");
  asset("Both", "ImageTextureResource", "Both.png");
  asset("Poster", "ImageTextureResource", "Poster.png");
  asset("Nobody", "ImageTextureResource", "Nobody.png");
  asset("Own", "ImageTextureResource", "Own.png",
        "[overrides]\ncompression = \"None\"\n");
  asset("Forced", "ImageTextureResource", "Forced.png",
        "[overrides]\ncompression = \"Normal\"\n");
  asset("Log", "ImageTextureResource", "Log.png",
        "[overrides]\ncolorSpace = \"ACEScg\"\n");
  asset("Pixels", "ImageTextureResource", "Pixels.png",
        "[overrides]\nmagFilter = \"Nearest\"\n");
  asset("Script", "ImageTextureResource", "Script.png");
  asset("Code", "ScriptResource", "Code.py");
  write("project/assets/Code.py", "picture = load('Script')\n");
  // By a material of its own, one in a scene, and a script.
  write("project/assets/A.res",
        "__type = \"PbrMaterial3dResource\"\nbaseColorMap = \"Wall\"\n"
        "normalMap = \"Bumps\"\nmetalnessRoughnessMap = \"Rough\"\n"
        "emissionColorMap = \"Script\"\ngeometryOcclusionMap = \"Both\"\n");
  write("project/assets/Main.scene",
        "[node]\npicture = \"Poster\"\nlist = [\"Both\"]\n[node.material]\n"
        "__type = \"UnlitMaterial3dResource\"\nbaseColorMap = \"Own\"\n"
        "[other.material]\n__type = \"LitMaterial3dResource\"\n"
        "baseColorMap = \"Log\"\nemissionColorMap = \"Pixels\"\n");

  PhPackedProject made;
  auto packed = pack(made);
  ASSERT_NE(packed, nullptr);
  const auto formatOf = [&](const std::string &name) {
    const auto bytes = packed->read("assets/" + name + ".png");
    if (!bytes)
      return PhPixelFormat::Unknown;
    // By whoever reads pictures, cooked or not.
    PhImage image;
    EXPECT_TRUE(PhDecodeImage(bytes->data(), bytes->size(), image, "png"));
    EXPECT_EQ(image.width(), 8);
    EXPECT_EQ(phIsCookedPicture(bytes->data(), bytes->size()),
              !image.mipmaps().empty());
    return image.format();
  };
  EXPECT_EQ(formatOf("Wall"), PhPixelFormat::BC7_RGBA);
  EXPECT_EQ(formatOf("Bumps"), PhPixelFormat::BC5_RG);
  EXPECT_EQ(formatOf("Rough"), PhPixelFormat::BC7_RGBA);
  EXPECT_EQ(formatOf("Forced"), PhPixelFormat::BC5_RG);
  for (const char *name :
       {"Both", "Poster", "Nobody", "Own", "Log", "Pixels", "Script"})
    EXPECT_EQ(formatOf(name), PhPixelFormat::RGB8) << name;
  EXPECT_EQ(made.compressed, 4u);
}

TEST_F(PhProjectPackTest, PicturesStayAsTheyAreWhenAskedTo) {
  picture("Wall.png");
  asset("Wall", "ImageTextureResource", "Wall.png",
        "[overrides]\ncompression = \"Color\"\n");
  const std::string before = onDisk("project/assets/Wall.png");
  PhPackedProject made;
  const auto packed = pack(made, false);
  ASSERT_NE(packed, nullptr);
  EXPECT_EQ(packed->read("assets/Wall.png"), bytesOf(before));
  EXPECT_EQ(made.compressed, 0u);
}

TEST_F(PhProjectPackTest, AModelIsInItAsItWasRead) {
  const std::string triangle = "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\n"
                               "vt 0 1\nusemtl Wood\nf 1/1 2/2 3/3\n";
  asset("Chair", "SceneContainer3dResource", "chair/Chair.obj");
  write("project/assets/chair/Chair.obj", "mtllib Chair.mtl\n" + triangle);
  write("project/assets/chair/Chair.mtl",
        "newmtl Wood\nKd 1 1 1\nmap_Kd wood.png\n");
  picture("chair/wood.png");
  picture("chair/unknown.png");
  // As the first, but a script opens it.
  asset("Table", "SceneContainer3dResource", "table/Table.obj");
  write("project/assets/table/Table.obj", "mtllib Table.mtl\n" + triangle);
  write("project/assets/table/Table.mtl",
        "newmtl Wood\nKd 1 1 1\nmap_Kd oak.png\n");
  picture("table/oak.png");
  write("project/assets/tool.py", "open('Table.obj')\n");
  // Nobody can read this one.
  asset("Broken", "SceneContainer3dResource", "Broken.gltf");
  write("project/assets/Broken.gltf", "{\"uri\": \"broken.png\"}");
  picture("broken.png");

  PhPackedProject made;
  const auto packed = pack(made);
  ASSERT_NE(packed, nullptr);
  EXPECT_EQ(made.inModels, (std::vector<std::string>{"assets/chair/Chair.mtl",
                                                     "assets/chair/wood.png"}));
  EXPECT_EQ(made.loose, (std::vector<std::string>{
                            "assets/Broken.gltf", "assets/broken.png",
                            "assets/chair/unknown.png",
                            "assets/table/Table.mtl", "assets/table/Table.obj",
                            "assets/table/oak.png", "assets/tool.py"}));
  EXPECT_FALSE(fs::exists(root / "project/assets/chair/wood.png"));
  const auto bytes = packed->read("assets/chair/Chair.obj");
  ASSERT_TRUE(bytes.has_value());
  Ph3dDecodeResult model;
  ASSERT_TRUE(phReadCookedModel(bytes->data(), bytes->size(), model));
  ASSERT_EQ(model.primitives.size(), 1u);
  EXPECT_EQ(model.primitives[0].mesh.indices.size(), 3u);
  ASSERT_EQ(model.textures.size(), 1u);
  ASSERT_NE(model.textures[0].picture, nullptr);
  EXPECT_EQ(model.textures[0].picture->format(), PhPixelFormat::BC7_RGBA);
  EXPECT_EQ(made.compressed, 1u);
}

// A part of a model that is shown elsewhere too, or says so itself, is as the
// file has it.
TEST_F(PhProjectPackTest, APictureOfAModelMayBeSomethingElseToo) {
  const std::string obj = "mtllib M.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\n"
                          "vt 1 0\nvt 0 1\nusemtl A\nf 1/1 2/2 3/3\n";
  const auto model = [&](const std::string &name, const std::string &more) {
    asset(name, "SceneContainer3dResource", name + "/M.obj", more);
    write("project/assets/" + name + "/M.obj", obj);
    write("project/assets/" + name + "/M.mtl",
          "newmtl A\nKd 1 1 1\nmap_Kd a.png\n");
    picture(name + "/a.png");
  };
  model("Shown", "");
  model("Told", "[subresourceOverrides.\"tex:textures/0\"]\n"
                "compression = \"None\"\n");
  model("Used", "");
  write("project/assets/Main.scene",
        "[node]\npicture = \"Shown#tex:textures/0\"\nmesh = \"Used#mesh:0\"\n");
  PhPackedProject made;
  const auto packed = pack(made);
  ASSERT_NE(packed, nullptr);
  const auto isCompressed = [&](const std::string &name) {
    const auto bytes = packed->read("assets/" + name + "/M.obj");
    Ph3dDecodeResult read;
    EXPECT_TRUE(bytes && phReadCookedModel(bytes->data(), bytes->size(), read));
    return read.textures.size() == 1 && read.textures[0].picture != nullptr;
  };
  EXPECT_FALSE(isCompressed("Shown"));
  EXPECT_FALSE(isCompressed("Told"));
  EXPECT_TRUE(isCompressed("Used"));
}

// One nobody may take out is in the pack, with all it is read with, or there is
// no pack.
TEST_F(PhProjectPackTest, WhatIsProtectedDoesNotStayBeside) {
  const std::string triangle = "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\n"
                               "vt 0 1\nusemtl Wood\nf 1/1 2/2 3/3\n";
  const std::string origin =
      "[origin]\nprovider = \"Site\"\nisProtected = true\n";
  const auto makeProject = [&] {
    fs::remove_all(root / "project");
    asset("Chair", "SceneContainer3dResource", "chair/Chair.obj", origin);
    write("project/assets/chair/Chair.obj", "mtllib Chair.mtl\n" + triangle);
    write("project/assets/chair/Chair.mtl",
          "newmtl Wood\nKd 1 1 1\nmap_Kd wood.png\n");
    picture("chair/wood.png");
    write("project/assets/notes.txt", "nobody's");
  };
  makeProject();
  PhPackedProject made;
  ASSERT_NE(pack(made), nullptr);
  EXPECT_EQ(made.loose, std::vector<std::string>{"assets/notes.txt"});

  const auto problem = [&](const std::string &name, const std::string &text) {
    fs::remove(root / "project.phpack");
    makeProject();
    write("project/assets/" + name, text);
    const PhPackedProject refused = phPackProject(
        root / "project", root / "project" / "assets", root / "project.phpack");
    EXPECT_FALSE(fs::exists(root / "project.phpack"));
    return refused.error;
  };
  EXPECT_TRUE(problem("tool.py", "open('Chair.obj')\n")
                  .starts_with("assets/chair/Chair.obj is under a licence"));
  EXPECT_TRUE(problem("tool.py", "open('wood.png')\n")
                  .starts_with("assets/chair/wood.png is under a licence"));
  // The asset may write its file in other letters, where that is the same file.
  EXPECT_TRUE(problem("Chair.asset", "id = \"Chair\"\nmode = \"Copy\"\n"
                                     "source = \"assets://chair/CHAIR.obj\"\n"
                                     "type = \"SceneContainer3dResource\"\n" +
                                         origin)
                  .starts_with("assets/chair/Chair.obj is under a licence"));
}
