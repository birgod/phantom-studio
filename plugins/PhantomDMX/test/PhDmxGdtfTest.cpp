#include "PhDmxGdtf.hpp"

#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include "PhDmxFixtures.hpp"
#include "PhDmxGdtfResource.hpp"
#include "PhDmxOutputResource.hpp"
#include <PhProject.hpp>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

// A moving head with a ring of three pixels, each described once and stood
// where its reference says, and a fan at an address of its own.
const char *const kGeometries = R"(
  <Geometries>
    <Geometry Name="Base">
      <Axis Name="Yoke"><Axis Name="Head"><Beam Name="Lens"/>
        <GeometryReference Name="Pixel 1" Geometry="Pixel">
          <Break DMXBreak="1" DMXOffset="1"/></GeometryReference>
        <GeometryReference Name="Pixel 2" Geometry="Pixel">
          <Break DMXBreak="1" DMXOffset="3"/></GeometryReference>
        <GeometryReference Name="Pixel 3" Geometry="Pixel">
          <Break DMXBreak="1" DMXOffset="1.5"/></GeometryReference>
      </Axis></Axis>
    </Geometry>
    <Geometry Name="Pixel"/>
  </Geometries>)";

const char *const kExtended = R"(
  <DMXMode Name="Extended" Geometry="Base"><DMXChannels>
    <DMXChannel DMXBreak="1" Offset="1,2" Geometry="Yoke"
                InitialFunction="Yoke_Pan.Pan.Pan 1">
      <LogicalChannel Attribute="Pan">
        <ChannelFunction Attribute="Pan" Default="32768/2"/>
      </LogicalChannel></DMXChannel>
    <DMXChannel DMXBreak="1" Offset="4" Geometry="Lens"
                InitialFunction="Lens_Shutter1.Shutter1.Open">
      <LogicalChannel Attribute="Shutter1">
        <ChannelFunction Name="Closed" Attribute="Shutter1" DMXFrom="0/1"
                         Default="0/1"/>
        <ChannelFunction Name="Open" Attribute="Shutter1" DMXFrom="51/1"
                         Default="255/1"/>
        <ChannelFunction Name="Strobe" Attribute="Shutter1Strobe"
                         DMXFrom="128/1">
          <ChannelSet Name="Slow" DMXFrom="128/1"/>
          <ChannelSet Name="" DMXFrom="140/1"/>
          <ChannelSet Name="Fast" DMXFrom="250/1"/>
        </ChannelFunction>
      </LogicalChannel></DMXChannel>
    <DMXChannel DMXBreak="1" Offset="3" Geometry="Lens">
      <LogicalChannel Attribute="Dimmer">
        <ChannelFunction Name="Dimmer" Attribute="Dimmer" Default="0/1"/>
      </LogicalChannel></DMXChannel>
    <DMXChannel DMXBreak="1" Offset="5" Geometry="Base" Default="7/1">
      <LogicalChannel Attribute="NoFeature"/></DMXChannel>
    <DMXChannel DMXBreak="1" Offset="None" Geometry="Base">
      <LogicalChannel Attribute="Tilt"/></DMXChannel>
    <DMXChannel DMXBreak="Overwrite" Offset="6" Geometry="Pixel">
      <LogicalChannel Attribute="ColorAdd_R"/></DMXChannel>
    <DMXChannel DMXBreak="Overwrite" Offset="7" Geometry="Pixel">
      <LogicalChannel Attribute="ColorAdd_G"/></DMXChannel>
    <DMXChannel DMXBreak="2" Offset="1" Geometry="Base">
      <LogicalChannel Attribute="Fan"/></DMXChannel>
  </DMXChannels></DMXMode>)";

const char *const kBasic = R"(
  <DMXMode Name="Basic" Geometry="Base"><DMXChannels>
    <DMXChannel Offset="1" Geometry="Lens">
      <LogicalChannel Attribute="Dimmer"/></DMXChannel>
  </DMXChannels></DMXMode>)";

std::string description(const std::string &modes,
                        const std::string &geometries = kGeometries) {
  return R"(<?xml version="1.0" encoding="UTF-8"?><GDTF DataVersion="1.2">
    <FixtureType Name="Aura" Manufacturer="Maker">)" +
         geometries + "<DMXModes>" + modes + "</DMXModes></FixtureType></GDTF>";
}

PhGdtfFixture read(const std::string &xml) {
  PhGdtfFixture fixture;
  std::string why;
  EXPECT_TRUE(phReadGdtfDescription(xml, fixture, why)) << why;
  return fixture;
}

// The level a lone channel of `offset` stands at with this for a default.
double defaultOf(const std::string &value, const std::string &offset) {
  const auto fixture = read(description(std::format(
      R"(<DMXMode Name="A" Geometry="Base"><DMXChannels>
         <DMXChannel Offset="{}" Geometry="Lens" Default="{}">
         <LogicalChannel Attribute="Dimmer"/></DMXChannel>
         </DMXChannels></DMXMode>)",
      offset, value)));
  return fixture.modes.at(0).channels.at(0).idle;
}

std::string little(uint32_t value, int bytes) {
  std::string out;
  for (int i = 0; i < bytes; ++i)
    out += static_cast<char>(value >> (8 * i) & 0xFF);
  return out;
}

// An archive of one file, not packed.
std::string zipOf(const std::string &name, const std::string &bytes) {
  uint32_t sum = ~0u;
  for (const char byte : bytes) {
    sum ^= static_cast<uint8_t>(byte);
    for (int i = 0; i < 8; ++i)
      sum = sum >> 1 ^ (sum & 1 ? 0xEDB88320u : 0u);
  }
  const auto size = static_cast<uint32_t>(bytes.size());
  // From the version that reads it to the length of what follows the name.
  const std::string about = little(20, 2) + little(0, 8) + little(~sum, 4) +
                            little(size, 4) + little(size, 4) +
                            little(static_cast<uint32_t>(name.size()), 2) +
                            little(0, 2);
  const std::string file = "PK\x03\x04" + about + name + bytes;
  const std::string list =
      "PK\x01\x02" + little(20, 2) + about + little(0, 14) + name;
  return file + list + "PK\x05\x06" + little(0, 4) + little(1, 2) +
         little(1, 2) + little(static_cast<uint32_t>(list.size()), 4) +
         little(static_cast<uint32_t>(file.size()), 4) + little(0, 2);
}

class GdtfFile : public ::testing::Test {
protected:
  GdtfFile() {
    _dir = std::filesystem::temp_directory_path() /
           std::format(
               "PhDmxGdtf {}",
               std::chrono::steady_clock::now().time_since_epoch().count());
    std::filesystem::create_directories(_dir);
  }
  ~GdtfFile() override {
    std::error_code ignored;
    std::filesystem::remove_all(_dir, ignored);
  }

  const std::filesystem::path &dir() const { return _dir; }
  std::string path() const { return (_dir / "Maker@Aura.gdtf").string(); }
  void write(const std::string &xml, const char *name = "description.xml") {
    std::ofstream(path(), std::ios::binary) << zipOf(name, xml);
  }
  std::shared_ptr<PhDmxGdtfResource> load() {
    auto file = std::make_shared<PhDmxGdtfResource>();
    file->loadSource(path());
    file->load();
    return file;
  }

private:
  std::filesystem::path _dir;
};

} // namespace

TEST(PhDmxGdtf, AModesChannelsAreRead) {
  const auto fixture = read(description(std::string(kExtended) + kBasic));
  EXPECT_EQ(fixture.name, "Aura");
  EXPECT_EQ(fixture.manufacturer, "Maker");
  ASSERT_EQ(fixture.modes.size(), 2u);
  ASSERT_TRUE(fixture.find("Basic"));
  EXPECT_EQ(fixture.find("Basic")->footprint, 1);
  EXPECT_FALSE(fixture.find("Other"));

  const PhGdtfMode &mode = *fixture.find("Extended");
  EXPECT_EQ(mode.footprint, 11);
  EXPECT_EQ(mode.elsewhere, 1);
  std::vector<std::string> names;
  std::vector<int> first;
  for (const auto &channel : mode.channels) {
    names.push_back(channel.name);
    first.push_back(channel.bytes.at(0) + 1);
  }
  // The pixels' as their references stand them: 6 and 7, 8 and 9, 10 and 11.
  EXPECT_EQ(names, (std::vector<std::string>{
                       "Pan", "Dimmer", "Shutter1", "", "Pixel 1_ColorAdd_R",
                       "Pixel 1_ColorAdd_G", "Pixel 2_ColorAdd_R",
                       "Pixel 2_ColorAdd_G", "Pixel 3_ColorAdd_R",
                       "Pixel 3_ColorAdd_G"}));
  EXPECT_EQ(first, (std::vector<int>{1, 3, 4, 5, 6, 7, 8, 9, 10, 11}));
  EXPECT_EQ(mode.channels[0].bytes, (std::vector<int>{0, 1}));
  EXPECT_DOUBLE_EQ(mode.channels[0].idle, 32768.0 / 65535.0);
  EXPECT_DOUBLE_EQ(mode.channels[2].idle, 1.0) << "that of Open";
  EXPECT_DOUBLE_EQ(mode.channels[3].idle, 7.0 / 255.0);

  EXPECT_NE(phGdtfInWords(mode).find(
                "4 Shutter1: Closed 0, Open 0.2, Slow 0.502, Fast 0.981\n"),
            std::string::npos)
      << phGdtfInWords(mode);
  EXPECT_NE(phGdtfInWords(mode).find("1,2 Pan\n"), std::string::npos);
}

TEST(PhDmxGdtf, ValuesFillAChannelOfAnotherSize) {
  EXPECT_DOUBLE_EQ(defaultOf("255/1", "1,2"), 1.0);
  EXPECT_DOUBLE_EQ(defaultOf("255/1s", "1,2"), 65280.0 / 65535.0);
  EXPECT_DOUBLE_EQ(defaultOf("128/1", "1,2"), 0x8080 / 65535.0);
  EXPECT_DOUBLE_EQ(defaultOf("32768/2", "1"), 128.0 / 255.0);
  EXPECT_DOUBLE_EQ(defaultOf("4660/2", "1,2,3"), 0x123412 / 16777215.0);
  EXPECT_DOUBLE_EQ(defaultOf("51", "1"), 0.2);
  for (const char *none : {"", "None", "256/1", "1/0", "1/9", "-1/1", "x/1"})
    EXPECT_DOUBLE_EQ(defaultOf(none, "1"), 0.0) << none;
}

TEST(PhDmxGdtf, ReferencesWithinReferencesAddUpAndEnd) {
  const std::string channel = R"(
    <DMXMode Name="A" Geometry="Bar"><DMXChannels>
      <DMXChannel Offset="1" Geometry="Dot">
        <LogicalChannel Attribute="Dimmer"/></DMXChannel>
    </DMXChannels></DMXMode>)";
  const auto bar = read(description(channel, R"(<Geometries>
    <Geometry Name="Bar">
      <GeometryReference Name="L" Geometry="Half">
        <Break DMXBreak="1" DMXOffset="1"/></GeometryReference>
      <GeometryReference Name="R" Geometry="Half">
        <Break DMXBreak="1" DMXOffset="11"/></GeometryReference>
    </Geometry>
    <Geometry Name="Half">
      <GeometryReference Name="1" Geometry="Dot"/>
      <GeometryReference Name="2" Geometry="Dot">
        <Break DMXBreak="1" DMXOffset="4"/></GeometryReference>
    </Geometry>
    <Beam Name="Dot"/></Geometries>)"));
  std::string all;
  for (const auto &each : bar.modes[0].channels)
    all += std::format("{}@{} ", each.name, each.bytes[0] + 1);
  EXPECT_EQ(all, "L_1_Dimmer@1 L_2_Dimmer@4 R_1_Dimmer@11 R_2_Dimmer@14 ");

  // One that holds itself, twice: it ends, whatever it comes to.
  read(description(channel, R"(<Geometries><Geometry Name="Bar">
    <GeometryReference Name="A" Geometry="Bar"/>
    <GeometryReference Name="B" Geometry="Bar"/>
    </Geometry></Geometries>)"));
}

TEST(PhDmxGdtf, WhatIsNoneIsSaid) {
  PhGdtfFixture fixture;
  std::string why;
  EXPECT_FALSE(phReadGdtfDescription("<GDTF", fixture, why));
  EXPECT_NE(why.find("no XML"), std::string::npos) << why;
  EXPECT_FALSE(phReadGdtfDescription("<a/>", fixture, why));
  EXPECT_NE(why.find("no fixture type"), std::string::npos) << why;
  EXPECT_FALSE(phReadGdtfDescription(description(""), fixture, why));
  EXPECT_NE(why.find("no DMX modes"), std::string::npos) << why;
}

// ── The file ───────────────────────────────────────────────────────────────

TEST_F(GdtfFile, IsReadFromItsArchive) {
  write(description(std::string(kExtended) + kBasic));
  const auto file = load();
  EXPECT_EQ(file->fixtureName(), "Aura");
  EXPECT_EQ(file->manufacturer(), "Maker");
  EXPECT_EQ(file->modeOptions(), "Extended\nBasic");
  EXPECT_EQ(file->channels().rfind("Extended: 11 channels\n", 0), 0u)
      << file->channels();
}

TEST_F(GdtfFile, OneThatIsNoneSaysWhy) {
  EXPECT_NE(load()->channels().find("no archive"), std::string::npos);
  write(description(kBasic), "other.xml");
  EXPECT_NE(load()->channels().find("no archive"), std::string::npos);
  std::ofstream(path(), std::ios::binary) << "no zip at all";
  EXPECT_NE(load()->channels().find("no archive"), std::string::npos);
}

TEST_F(GdtfFile, ItsChannelsAreARigsActuators) {
  write(description(std::string(kExtended) + kBasic));
  const auto file = load();
  PhDmxOutputResource output;
  output.setFixtures("1.1 Aura x2: @Aura\n1.101 Wash: @Aura basic\n");
  EXPECT_NE(output.patch().find("'@Aura': no such fixture type"),
            std::string::npos)
      << output.patch();
  output.setFixtureTypes(
      {{"Aura", PhRef<PhDmxGdtfResource>(file), "Extended"},
       {"Aura basic", PhRef<PhDmxGdtfResource>(file), "Basic"}});
  EXPECT_EQ(output.patch(), "1.1-11 Aura 1\n1.12-22 Aura 2\n1.101-101 Wash\n");
  EXPECT_TRUE(output.findActuator("Aura 2/Pixel 3_ColorAdd_G"));

  auto levels = output.levels();
  EXPECT_EQ(levels[1][0], 0x80);
  EXPECT_EQ(levels[1][1], 0x00);
  EXPECT_EQ(levels[1][3], 255); // open
  EXPECT_EQ(levels[1][4], 7);   // of nothing, at its default all the same
  output.commandActuator("Aura 2/Pixel 3_ColorAdd_G", 1.0f);
  output.commandActuator("Aura 2/Pan", 1.0f);
  levels = output.levels();
  EXPECT_EQ(levels[1][11 + 10], 255);
  EXPECT_EQ(levels[1][11], 255);
  EXPECT_EQ(levels[1][12], 255);

  // Another version of the file, or another mode.
  const auto pan = output.findActuator("Aura 2/Pan");
  write(description(kBasic));
  file->reload();
  EXPECT_NE(
      output.patch().find("'@Aura': it has no mode 'Extended', only Basic"),
      std::string::npos)
      << output.patch();
  write(description(std::string(kBasic) + kExtended));
  file->reload();
  EXPECT_EQ(output.patch(), "1.1-11 Aura 1\n1.12-22 Aura 2\n1.101-101 Wash\n");

  // No mode is the first; and a type nothing asks for any more is let go.
  output.setFixtureTypes(
      {{"Aura", PhRef<PhDmxGdtfResource>(file), ""}, {"Aura basic", {}, ""}});
  EXPECT_NE(output.patch().find("1.2-2 Aura 2\n"), std::string::npos)
      << output.patch();
  EXPECT_NE(output.patch().find("'@Aura basic': it has no file"),
            std::string::npos)
      << output.patch();
}

// The list names a type, the type an asset: all of it is there again.
TEST_F(GdtfFile, ComesBackWithItsProject) {
  PhEngineConfig config;
  config.gpu = PhEngineGpu::Off;
  config.display = PhEngineDisplay::Off;
  config.safeMode = true; // the types are this program's, not the plugin's
  config.userDir = (dir() / "user").string();
  auto &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize(config));
  write(description(std::string(kBasic) + kExtended));
  const std::string folder = (dir() / "project").string();
  const std::string expected = "1.1-11 Wash 1\n1.12-22 Wash 2\n";
  std::string rigPath;
  std::string filePath;
  EXPECT_TRUE(PhProject::create(folder, "Rig"));
  if (const PhProject *project = engine.openProject(folder)) {
    auto *assets = engine.findSubsystem<PhAssetServer>();
    const auto imported = assets->importAsset(path(), project->assetsRoot());
    EXPECT_TRUE(imported.succeeded);
    filePath = imported.path;
    rigPath = project->assetsRoot() + "/Rig.asset";
    EXPECT_TRUE(assets->createAsset("DmxOutputResource", rigPath));
    const auto file = std::dynamic_pointer_cast<PhDmxGdtfResource>(
        assets->openAsset(filePath));
    const auto rig = std::dynamic_pointer_cast<PhDmxOutputResource>(
        assets->openAsset(rigPath));
    if (file && rig) {
      rig->setFixtureTypes(
          {{"Aura", PhRef<PhDmxGdtfResource>(file), "Extended"}});
      rig->setFixtures("1.1 Wash x2: @Aura");
      EXPECT_EQ(rig->patch(), expected);
    } else {
      ADD_FAILURE() << "no assets: " << filePath;
    }
    assets->saveAssets();
  }
  engine.closeProject();
  if (engine.openProject(folder)) {
    const auto rig = std::dynamic_pointer_cast<PhDmxOutputResource>(
        engine.findSubsystem<PhAssetServer>()->openAsset(rigPath));
    ASSERT_TRUE(rig);
    EXPECT_EQ(rig->patch(), expected);
    ASSERT_EQ(rig->fixtureTypes().size(), 1u);
    EXPECT_EQ(rig->fixtureTypes()[0].mode, "Extended");
    EXPECT_EQ(rig->fixtureTypes()[0].modeOptions(), "Basic\nExtended");
  }
  engine.closeProject();
  engine.finalize();
}

TEST(PhDmxFixtures, ATypeStandsForTheChannels) {
  PhDmxFixtureChannels par;
  par.footprint = 3;
  par.channels = {{"Dimmer", {2, 0}, false, 0.5}};
  std::string asked;
  std::vector<std::string> problems;
  const auto list = phDmxParseFixtures(
      "1.10 Par x2: @LED Par 64  # two\n1.1 A: @\n1.5 B: @LED Par\n", &problems,
      [&](const std::string &type,
          std::string &why) -> std::optional<PhDmxFixtureChannels> {
        asked += type + ";";
        if (type == "LED Par 64")
          return par;
        why = "none";
        return std::nullopt;
      });
  EXPECT_EQ(asked, "LED Par 64;;LED Par;");
  ASSERT_EQ(list.size(), 2u);
  EXPECT_EQ(list[1].name, "Par 2");
  EXPECT_EQ(list[1].address, 13);
  EXPECT_EQ(list[1].channels[0].bytes, (std::vector<int>{2, 0}));
  EXPECT_EQ(problems, (std::vector<std::string>{"line 2: '@': none",
                                                "line 3: '@LED Par': none"}));
}
