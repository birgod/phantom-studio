#include "serialization/PhArchive.hpp"

#include "reflection/PhCallableBuilder.hpp"
#include "reflection/PhVariant.hpp"
#include "serialization/PhArchiveFile.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// A document is built in one expression, object and array said outright.
TEST(PhArchiveTest, BuildsADocumentInOneExpression) {
  const PhArchive doc = PhArchive::object({
      {"type", "object"},
      {"required", PhArchive::array({"path", "mode"})},
      {"count", 3},
      {"ratio", 1.5},
      {"enabled", true},
      {"note", nullptr},
  });

  ASSERT_TRUE(doc.isObject());
  EXPECT_EQ(doc["type"], "object");
  EXPECT_EQ(doc["required"].size(), 2u);
  EXPECT_EQ(doc["required"][1], "mode");
  EXPECT_TRUE(doc["count"].isInt());
  EXPECT_TRUE(doc["ratio"].isDouble());
  EXPECT_TRUE(doc["enabled"].isBool());
  EXPECT_TRUE(doc["note"].isNull());
  EXPECT_TRUE(doc.has("note"));
  EXPECT_EQ(doc.toJson(),
            R"({"type":"object","required":["path","mode"],)"
            R"("count":3,"ratio":1.5,"enabled":true,"note":null})");
}

// Members keep the order the text has them in, so what is parsed and dumped
// again is the same text, and the same tree.
TEST(PhArchiveTest, JsonKeepsMemberOrder) {
  const std::string text = R"({"zeta":1,"alpha":{"b":true,"a":[1,2.5,"x"]}})";
  bool ok = false;
  const PhArchive doc = PhArchive::fromJson(text, &ok);
  ASSERT_TRUE(ok);
  ASSERT_EQ(doc.members().size(), 2u);
  EXPECT_EQ(doc.members()[0].first, "zeta");
  EXPECT_EQ(doc.members()[1].first, "alpha");
  EXPECT_EQ(doc.toJson(), text);

  const PhArchive reparsed = PhArchive::parse(doc.dump(PhArchive::Format::JSON),
                                              PhArchive::Format::JSON, &ok);
  ASSERT_TRUE(ok);
  EXPECT_EQ(reparsed, doc);
}

TEST(PhArchiveTest, JsonIndentPrettyPrints) {
  const PhArchive doc = PhArchive::object({{"a", 1}});
  EXPECT_EQ(doc.toJson(2), "{\n  \"a\": 1\n}");
}

// A few kilobytes of brackets would use up the stack of whoever reads them.
TEST(PhArchiveTest, JsonNestedTooDeeplyIsMalformed) {
  const auto nested = [](int depth) {
    return std::string(depth, '[') + std::string(depth, ']');
  };
  bool ok = false;
  EXPECT_TRUE(PhArchive::fromJson(nested(512), &ok).isArray());
  EXPECT_TRUE(ok);
  for (const int depth : {513, 1000000}) {
    EXPECT_TRUE(PhArchive::fromJson(nested(depth), &ok).isNull());
    EXPECT_FALSE(ok);
    std::string error;
    PhArchive::parse(nested(depth), PhArchive::Format::JSON, &ok, &error);
    EXPECT_FALSE(ok);
    EXPECT_NE(error.find("deep"), std::string::npos) << error;
  }
  // Beside one another, and in a text, they are not in one another.
  std::string many = "[", quoted = "[\"\\\"";
  for (int i = 0; i < 2000; ++i) {
    many += i ? ",[]" : "[]";
    quoted += "[{";
  }
  PhArchive::fromJson(many + "]", &ok);
  EXPECT_TRUE(ok);
  PhArchive::fromJson(quoted + "\"]", &ok);
  EXPECT_TRUE(ok);
}

TEST(PhArchiveTest, MalformedJsonIsNullAndNotOk) {
  bool ok = true;
  EXPECT_TRUE(PhArchive::fromJson("{\"a\":", &ok).isNull());
  EXPECT_FALSE(ok);

  // The literal null is a document, not a failure.
  EXPECT_TRUE(PhArchive::fromJson("null", &ok).isNull());
  EXPECT_TRUE(ok);

  EXPECT_TRUE(PhArchive::parse("[1,", PhArchive::Format::JSON, &ok).isNull());
  EXPECT_FALSE(ok);
}

// What is wrong with a document that does not parse is said, for a person
// (a plugin's manifest, a theme): in every format, and nothing when it parses.
TEST(PhArchiveTest, ParseSaysWhatIsWrong) {
  bool ok = true;
  std::string error;
  EXPECT_TRUE(
      PhArchive::parse("a = 1\nb = = 2\n", PhArchive::Format::TOML, &ok, &error)
          .isNull());
  EXPECT_FALSE(ok);
  EXPECT_NE(error.find("line 2"), std::string::npos) << error;

  for (const auto &[text, format] :
       {std::pair{"[1,", PhArchive::Format::JSON},
        std::pair{"<a><b></a>", PhArchive::Format::XML},
        std::pair{"a: [1,", PhArchive::Format::YAML}}) {
    error.clear();
    PhArchive::parse(text, format, &ok, &error);
    EXPECT_FALSE(ok) << text;
    EXPECT_FALSE(error.empty()) << text;
  }

  const PhArchive read =
      PhArchive::parse("[panel]\nqml = \"Panel.qml\"\nkinds = [\"a\", \"b\"]\n",
                       PhArchive::Format::TOML, &ok, &error);
  EXPECT_TRUE(ok);
  EXPECT_TRUE(error.empty()) << error;
  EXPECT_EQ(read["panel"]["qml"], "Panel.qml");
  EXPECT_EQ(read["panel"]["kinds"].size(), 2u);
}

// Text that is not UTF-8 -- a model's output cut mid-character, say -- is
// written with U+FFFD rather than refused.
TEST(PhArchiveTest, BadUtf8IsReplacedNotThrown) {
  const PhArchive doc = PhArchive::object({{"text", std::string("ok\xff")}});
  std::string json;
  EXPECT_NO_THROW(json = doc.toJson());
  EXPECT_EQ(json, "{\"text\":\"ok\xEF\xBF\xBD\"}");
}

// Reading a const document never inserts: a path that is not there reads as
// null all the way down.
TEST(PhArchiveTest, ConstReadsNeverInsert) {
  const PhArchive doc = PhArchive::object({{"usage", PhArchive::object({
                                                         {"input", 12},
                                                     })}});
  EXPECT_EQ(doc["usage"]["input"].asInt(), 12);
  EXPECT_TRUE(doc["usage"]["output"].isNull());
  EXPECT_TRUE(doc["missing"]["deeper"].isNull());
  EXPECT_TRUE(doc["usage"][5].isNull());
  EXPECT_EQ(doc.size(), 1u);
  EXPECT_EQ(doc["usage"].size(), 1u);
}

// Indexing a mutable node fills up to the index with nulls, as JSON
// writers expect.
TEST(PhArchiveTest, MutableIndexGrowsTheArray) {
  PhArchive list;
  list[2] = 5;
  ASSERT_TRUE(list.isArray());
  ASSERT_EQ(list.size(), 3u);
  EXPECT_TRUE(list[0].isNull());
  EXPECT_TRUE(list[1].isNull());
  EXPECT_EQ(list[2].asInt(), 5);
  EXPECT_FALSE(list.empty());
  EXPECT_TRUE(PhArchive::array().empty());
}

TEST(PhArchiveTest, ValueReadsTypedWithADefault) {
  const PhArchive doc = PhArchive::object({
      {"name", "lamp"},
      {"count", 7},
      {"scale", 0.5},
      {"on", true},
      {"nothing", nullptr},
  });

  EXPECT_EQ(doc.value("name", "unnamed"), "lamp");
  EXPECT_EQ(doc.value("count", 0), 7);
  EXPECT_DOUBLE_EQ(doc.value("scale", 1.0), 0.5);
  EXPECT_FLOAT_EQ(doc.value("scale", 1.0f), 0.5f);
  EXPECT_TRUE(doc.value("on", false));
  EXPECT_EQ(doc.value<uint8_t>("count", 0), 7);
  EXPECT_EQ(doc.value<std::string>("name", {}), "lamp");

  // Missing, null and the wrong type all read as the default.
  EXPECT_EQ(doc.value("missing", "fallback"), "fallback");
  EXPECT_EQ(doc.value("nothing", 42), 42);
  EXPECT_EQ(doc.value("name", 42), 42);
  EXPECT_EQ(doc.value("count", "text"), "text");

  // A whole number reads as a real, and a real as a (truncated) integer.
  EXPECT_DOUBLE_EQ(doc["count"].as<double>(), 7.0);
  EXPECT_EQ(doc["scale"].as<int>(), 0);
}

// A node as the default: the member whatever it holds, else the default.
TEST(PhArchiveTest, ValueReadsANodeWithADefault) {
  const PhArchive doc = PhArchive::object(
      {{"input", PhArchive::object({{"x", 1}})}, {"nothing", nullptr}});

  EXPECT_EQ(doc.value("input", PhArchive::object()),
            PhArchive::object({{"x", 1}}));
  EXPECT_EQ(doc.value("missing", PhArchive::object()), PhArchive::object());
  EXPECT_EQ(doc.value("nothing", PhArchive::array()), PhArchive::array());
}

template <typename T>
concept hasElements = requires { std::declval<T>().elements(); };
template <typename T>
concept hasMembers = requires { std::declval<T>().members(); };

// What would compile into a bug does not compile: braces that only look like
// an object, and a walk over a node that is gone before the walk begins.
TEST(PhArchiveTest, MisleadingUsesDoNotCompile) {
  static_assert(
      !std::is_constructible_v<PhArchive,
                               std::initializer_list<PhArchive::Member>>);
  static_assert(!std::is_convertible_v<std::initializer_list<PhArchive::Member>,
                                       PhArchive>);
  static_assert(!hasElements<PhArchive>); // a temporary
  static_assert(!hasMembers<const PhArchive>);
  static_assert(hasElements<PhArchive &>);
  static_assert(hasMembers<const PhArchive &>);
}

TEST(PhArchiveTest, EveryIntegerWidthIsAnInt) {
  EXPECT_TRUE(PhArchive(int8_t{-3}).isInt());
  EXPECT_TRUE(PhArchive(uint16_t{3}).isInt());
  EXPECT_TRUE(PhArchive(3).isInt());
  EXPECT_TRUE(PhArchive(3L).isInt());
  EXPECT_TRUE(PhArchive(size_t{3}).isInt());
  EXPECT_EQ(PhArchive(int8_t{-3}).asInt(), -3);
  EXPECT_TRUE(PhArchive(1.5f).isDouble());
  EXPECT_TRUE(PhArchive(true).isBool());
}

// An unsigned past INT64_MAX is an integer still, every digit kept, instead of
// wrapping to a negative: a uint64 member of a message goes through whole.
TEST(PhArchiveTest, LargeUnsignedKeepsEveryDigit) {
  constexpr uint64_t kTop = (uint64_t{1} << 63) + 1; // a double would lose 1
  const PhArchive top(kTop);
  EXPECT_TRUE(top.isInt());
  EXPECT_EQ(top.as<uint64_t>(), kTop);
  EXPECT_EQ(top.asInt(), std::numeric_limits<int64_t>::max());
  EXPECT_GT(top.asDouble(), 0.0);
  EXPECT_TRUE(top.asBool());
  EXPECT_EQ(top.toJson(), "9223372036854775809");

  constexpr uint64_t kMax = std::numeric_limits<uint64_t>::max();
  const PhArchive max = PhArchive::fromJson("18446744073709551615");
  EXPECT_TRUE(max.isInt());
  EXPECT_EQ(max.as<uint64_t>(), kMax);
  EXPECT_EQ(max, PhArchive(kMax));
  EXPECT_EQ(max.toVariant().toUInt64(), kMax);
  EXPECT_EQ(PhArchive::fromVariant(PhVariant(kMax)), max);

  // In each format that has such integers; TOML's stop at INT64_MAX.
  const PhArchive doc = PhArchive::object({{"n", kTop}});
  for (const auto format : {PhArchive::Format::JSON, PhArchive::Format::YAML,
                            PhArchive::Format::XML}) {
    bool ok = false;
    const PhArchive back = PhArchive::parse(doc.dump(format), format, &ok);
    ASSERT_TRUE(ok) << doc.dump(format);
    EXPECT_EQ(back, doc) << doc.dump(format);
  }

  // One representation per value: INT64_MAX itself is the plain kind.
  const PhArchive fits = PhArchive::fromJson("9223372036854775807");
  EXPECT_TRUE(fits.isInt());
  EXPECT_EQ(fits.asInt(), std::numeric_limits<int64_t>::max());
  EXPECT_EQ(fits, PhArchive(std::numeric_limits<int64_t>::max()));
  EXPECT_EQ(fits, PhArchive(uint64_t{9223372036854775807u}));
  EXPECT_EQ(fits.toJson(), "9223372036854775807");
  EXPECT_EQ(PhArchive(int64_t{-1}).as<uint64_t>(), kMax); // as a cast would
}

// A node named "0" read back as a number, and setting the name failed.
TEST(PhArchiveTest, TextThatLooksLikeAnotherValueStaysText) {
  PhArchive doc = PhArchive::object();
  PhArchive list = PhArchive::array();
  for (const char *text :
       {"0", "40", "1.5", "1e5", "yes", "false", "null", "~", "", "a: b", "- x",
        "two\nlines", "007e1234", "plain"}) {
    doc[text] = PhArchive(std::string(text));
    list.push(PhArchive(std::string(text)));
  }
  doc["list"] = list;
  doc["number"] = PhArchive(40);
  doc["truth"] = PhArchive(true);
  doc["whole"] = PhArchive(2.0); // stays a double, not an int
  doc["half"] = PhArchive(0.5);
  bool ok = false;
  const std::string text = doc.dump(PhArchive::Format::YAML);
  const PhArchive back = PhArchive::parse(text, PhArchive::Format::YAML, &ok);
  ASSERT_TRUE(ok) << text;
  EXPECT_EQ(back, doc) << text;
  EXPECT_NE(text.find("plain: plain"), std::string::npos)
      << "what reads as itself is not quoted: " << text;
}

// Text without quotes, as a person may have written it.
TEST(PhArchiveTest, PlainYamlIsWhatItLooksLike) {
  const auto read = [](const std::string &text) {
    bool ok = false;
    const PhArchive doc =
        PhArchive::parse("a: " + text, PhArchive::Format::YAML, &ok);
    EXPECT_TRUE(ok) << text;
    return doc["a"];
  };
  const auto expectInt = [&](const char *text, int64_t value) {
    EXPECT_EQ(read(text).type(), PhArchive::Type::Int) << text;
    EXPECT_EQ(read(text).asInt(), value) << text;
  };
  const auto expectDouble = [&](const char *text, double value) {
    EXPECT_EQ(read(text).type(), PhArchive::Type::Double) << text;
    EXPECT_EQ(read(text).asDouble(), value) << text;
  };
  const auto expectBool = [&](const char *text, bool value) {
    EXPECT_EQ(read(text).type(), PhArchive::Type::Bool) << text;
    EXPECT_EQ(read(text).asBool(), value) << text;
  };
  const auto expectText = [&](const char *text) {
    EXPECT_EQ(read(text).type(), PhArchive::Type::String) << text;
    EXPECT_EQ(read(text).asString(), text) << text;
  };
  expectInt("0", 0);
  expectInt("-0", 0);
  expectInt("42", 42);
  expectInt("+42", 42);
  expectInt("-9223372036854775808", std::numeric_limits<int64_t>::min());
  expectInt("0x1F", 31);
  expectInt("017", 15);
  EXPECT_EQ(read("18446744073709551615").as<uint64_t>(),
            std::numeric_limits<uint64_t>::max());
  expectDouble("0.5", 0.5);
  expectDouble("-0.0", -0.0);
  expectDouble("1.", 1.0);
  expectDouble(".5", 0.5);
  expectDouble("-12.25e-2", -0.1225);
  expectDouble("1e3", 1000.0);
  expectDouble("1E3", 1000.0);
  expectDouble("0.30000000000000004", 0.30000000000000004);
  expectDouble(".inf", std::numeric_limits<double>::infinity());
  expectDouble("-.inf", -std::numeric_limits<double>::infinity());
  EXPECT_NE(read(".nan").asDouble(), read(".nan").asDouble());
  expectBool("true", true);
  expectBool("False", false);
  expectBool("yes", true);
  expectBool("off", false);
  for (const char *text :
       {"tRue", "truely", "abc", "e5", "inf", "nan", "1.5e", "1.2.3", "12abc",
        "--1", "12-34", "0a1b2c3d-0000-4000-8000-0123456789ab",
        "12345678-0000-4000-8000-0123456789ab", "_1", "/a/b"})
    expectText(text);
  EXPECT_TRUE(read("~").isNull());
  EXPECT_TRUE(read("null").isNull());
}

// What was parsed ahead is what is read, as long as the file has not changed.
TEST(PhArchiveTest, AFileParsedAheadIsStillReadAsItIs) {
  const std::string path =
      (std::filesystem::temp_directory_path() / "PhArchiveAhead.yaml").string();
  const auto write = [&](const char *text) {
    std::ofstream(path, std::ios::binary) << text;
  };
  const auto read = [&] {
    const auto doc = PhArchiveFile::read(path, PhArchive::Format::YAML);
    return doc ? (*doc)["a"].asInt() : -1;
  };
  const auto ahead = [&](const char *text) {
    PhArchiveFile::parseAhead(path, PhArchive::Format::YAML, text);
  };
  write("a: 1\n");
  ahead("a: 1\n");
  EXPECT_EQ(read(), 1);
  EXPECT_EQ(read(), 1) << "parsed anew, once that is taken";
  ahead("a: 1\n");
  write("a: 2\n");
  EXPECT_EQ(read(), 2) << "saved again meanwhile";
  ahead("a: [2");
  EXPECT_EQ(read(), 2);
  ahead("a: 2\n");
  std::filesystem::remove(path);
  EXPECT_EQ(read(), -1) << "gone meanwhile";
}

TEST(PhArchiveTest, ToVariantGivesUntypedValues) {
  const PhArchive doc = PhArchive::object({
      {"list", PhArchive::array({1, "two"})},
      {"n", 4},
      {"none", nullptr},
  });

  const PhVariant value = doc.toVariant();
  auto map = value.getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(map);
  ASSERT_EQ(map->size(), 3u);
  EXPECT_EQ(map->at("n").toInt64(), 4);
  EXPECT_TRUE(map->at("none").isNull());

  auto list = map->at("list").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(list);
  ASSERT_EQ(list->size(), 2u);
  EXPECT_EQ((*list)[0].toInt64(), 1);
  EXPECT_EQ((*list)[1].toString(), "two");

  // Back again: the same tree (keys were already in the map's order).
  EXPECT_EQ(PhArchive::fromVariant(value), doc);
}

TEST(PhArchiveTest, FromVariantReadsScalars) {
  EXPECT_TRUE(PhArchive::fromVariant(PhVariant()).isNull());
  EXPECT_TRUE(PhArchive::fromVariant(PhVariant(nullptr)).isNull());
  EXPECT_EQ(PhArchive::fromVariant(PhVariant(true)), true);
  EXPECT_EQ(PhArchive::fromVariant(PhVariant(int32_t{-9})), -9);
  EXPECT_EQ(PhArchive::fromVariant(PhVariant(uint8_t{9})), 9);
  EXPECT_EQ(PhArchive::fromVariant(PhVariant(2.5f)), 2.5);
  EXPECT_EQ(PhArchive::fromVariant(PhVariant("text")), "text");
  EXPECT_TRUE(
      PhArchive::fromVariant(PhVariant(std::numeric_limits<uint64_t>::max()))
          .isInt());
}

// Any reflected container reads as an array or an object.
TEST(PhArchiveTest, FromVariantReadsReflectedContainers) {
  PhReflectionDetail::ensureContainerRegistered<std::vector<int>>();
  PhReflectionDetail::ensureContainerRegistered<std::map<std::string, int>>();

  const PhArchive list = PhArchive::fromVariant(
      PhVariant(std::make_shared<std::vector<int>>(std::vector<int>{3, 1, 2})));
  EXPECT_EQ(list, PhArchive::array({3, 1, 2}));

  const PhArchive map = PhArchive::fromVariant(
      PhVariant(std::make_shared<std::map<std::string, int>>(
          std::map<std::string, int>{{"a", 1}, {"b", 2}})));
  EXPECT_EQ(map, PhArchive::object({{"a", 1}, {"b", 2}}));
}

namespace {
struct Unreflected {
  int value = 0;
};
} // namespace

// What is neither a value nor a container is the caller's to put in words.
TEST(PhArchiveTest, FromVariantLeavesOtherObjectsNull) {
  EXPECT_TRUE(PhArchive::fromVariant(PhVariant(std::make_shared<Unreflected>()))
                  .isNull());
}

// A list that holds itself stops instead of recursing for ever.
TEST(PhArchiveTest, FromVariantStopsOnACycle) {
  auto list = std::make_shared<std::vector<PhVariant>>();
  list->push_back(PhVariant(list));
  const PhArchive archive = PhArchive::fromVariant(PhVariant(list));
  EXPECT_TRUE(archive.isArray());
  list->clear(); // break the cycle so the list is freed
}
