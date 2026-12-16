#include "ai/PhConversationMemory.hpp"
#include "ai/PhStructuredOutput.hpp"
#include "serialization/PhJsonSchema.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>

#include <gtest/gtest.h>

using Json = PhArchive;

namespace {

Json schemaOf(const char *text) { return Json::fromJson(text); }

bool says(const std::vector<std::string> &issues, const std::string &part) {
  return std::any_of(issues.begin(), issues.end(), [&](const auto &issue) {
    return issue.find(part) != std::string::npos;
  });
}

const char *kTriage = R"({
  "type": "object",
  "properties": {
    "category": {"enum": ["incident", "question", "request"]},
    "urgent": {"type": "boolean"},
    "summary": {"type": "string", "minLength": 1}
  },
  "required": ["category", "urgent", "summary"],
  "additionalProperties": false
})";

} // namespace

TEST(PhJsonSchema, AValueThatFitsHasNoIssues) {
  EXPECT_TRUE(phJsonSchemaIssues(Json::fromJson(R"({"category": "incident",
      "urgent": true, "summary": "down"})"),
                                 schemaOf(kTriage))
                  .empty());
}

TEST(PhJsonSchema, EachIssueSaysWhereItIs) {
  const auto issues = phJsonSchemaIssues(
      Json::fromJson(R"({"category": "bug", "urgent": "yes", "extra": 1})"),
      schemaOf(kTriage));
  EXPECT_TRUE(says(issues, "category: should be one of")) << issues.size();
  EXPECT_TRUE(says(issues, "urgent:"));
  EXPECT_TRUE(says(issues, "summary: is missing"));
  EXPECT_TRUE(says(issues, "extra"));
}

TEST(PhJsonSchema, ItemsNumbersAndStringsAreChecked) {
  const Json schema = schemaOf(R"({
    "type": "array", "minItems": 1, "uniqueItems": true,
    "items": {"type": "object", "properties": {
      "n": {"type": "integer", "minimum": 0, "maximum": 10, "multipleOf": 2},
      "s": {"type": "string", "pattern": "^[a-z]+$", "maxLength": 3}}}})");
  EXPECT_TRUE(
      phJsonSchemaIssues(Json::fromJson(R"([{"n": 4, "s": "ab"}])"), schema)
          .empty());
  const auto issues = phJsonSchemaIssues(
      Json::fromJson(R"([{"n": 11, "s": "ABCD"}, {"n": 3}])"), schema);
  EXPECT_TRUE(says(issues, "[0].n"));
  EXPECT_TRUE(says(issues, "[0].s"));
  EXPECT_TRUE(says(issues, "[1].n"));
  EXPECT_FALSE(phJsonSchemaIssues(Json::array(), schema).empty());
  EXPECT_FALSE(
      phJsonSchemaIssues(Json::fromJson(R"([{"n": 2}, {"n": 2}])"), schema)
          .empty());
}

TEST(PhJsonSchema, CombinationsAndReferences) {
  const Json schema = schemaOf(R"({
    "$defs": {"name": {"type": "string"}},
    "anyOf": [{"$ref": "#/$defs/name"}, {"type": "number"}]})");
  EXPECT_TRUE(phJsonSchemaIssues(Json("x"), schema).empty());
  EXPECT_TRUE(phJsonSchemaIssues(Json(3.0), schema).empty());
  EXPECT_FALSE(phJsonSchemaIssues(Json(true), schema).empty());
  EXPECT_FALSE(
      phJsonSchemaIssues(Json(1.0), schemaOf(R"({"not": {"type": "number"}})"))
          .empty());
  // An integer is a number; a whole number written as 2.0 is an integer.
  EXPECT_TRUE(
      phJsonSchemaIssues(Json(int64_t(2)), schemaOf(R"({"type": "number"})"))
          .empty());
  EXPECT_TRUE(
      phJsonSchemaIssues(Json(2.0), schemaOf(R"({"type": "integer"})")).empty());
}

TEST(PhJsonSchema, ASchemaThatIsNotJsonIsSaid) {
  EXPECT_TRUE(phJsonSchemaError(kTriage).empty());
  EXPECT_FALSE(phJsonSchemaError("{\"type\": ").empty());
  EXPECT_FALSE(phJsonSchemaError("[1, 2]").empty()); // not a schema object
}

TEST(PhStructuredOutput, TheJsonIsFoundWhereverTheModelPutIt) {
  EXPECT_EQ((*phJsonInReply(R"( {"a": 1} )"))["a"].asInt(), 1);
  EXPECT_EQ(
      (*phJsonInReply("Here it is:\n```json\n{\"a\": 2}\n```\nDone."))["a"]
          .asInt(),
      2);
  EXPECT_EQ((*phJsonInReply("Sure! {\"a\": \"}{\", \"b\": 3} hope it helps"))
                ["b"]
                    .asInt(),
            3);
  EXPECT_EQ(
      (*phJsonInReply("<think>maybe {\"a\": 0}</think>\n{\"a\": 4}"))["a"]
          .asInt(),
      4);
  EXPECT_EQ((*phJsonInReply("[1, 2]")).size(), 2u);
  EXPECT_FALSE(phJsonInReply("no json here").has_value());
  EXPECT_FALSE(phJsonInReply("{broken").has_value());
}

TEST(PhConversationMemory, AStoreInMemoryKeepsTheLatestOfEachConversation) {
  PhMemoryConversationStore store;
  PhConversationMemory memory{
      std::shared_ptr<PhConversationStore>(&store, [](auto *) {}), "k", 4};
  for (int i = 0; i < 3; ++i)
    memory.add("q" + std::to_string(i), "r" + std::to_string(i));
  const auto kept = memory.load();
  ASSERT_EQ(kept.size(), 4u);
  EXPECT_EQ(kept[0].content, "q1");
  EXPECT_EQ(kept[0].role, PhAiRole::User);
  EXPECT_EQ(kept[3].content, "r2");
  EXPECT_EQ(kept[3].role, PhAiRole::Assistant);
  EXPECT_TRUE(store.load("other", 10).empty());
  EXPECT_EQ(phConversationText({kept[2], kept[3]}), "User: q2\nYou: r2\n");
  store.clear("k");
  EXPECT_TRUE(store.load("k", 10).empty());
}

TEST(PhConversationMemory, AStoreOfFilesOutlivesItsObject) {
  const auto folder =
      std::filesystem::temp_directory_path() /
      ("ph-conversations-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  {
    PhFileConversationStore store(folder);
    store.append("user/42: talk", {{PhAiRole::User, "hello"},
                                   {PhAiRole::Assistant, "hi"}});
    // A key is a file name only after it is made one.
    EXPECT_EQ(store.fileOf("user/42: talk").parent_path(), folder);
    EXPECT_NE(store.fileOf("a/b"), store.fileOf("a_b"));
  }
  PhFileConversationStore again(folder);
  const auto kept = again.load("user/42: talk", 10);
  ASSERT_EQ(kept.size(), 2u);
  EXPECT_EQ(kept[1].content, "hi");
  EXPECT_EQ(again.load("user/42: talk", 1).size(), 1u);
  again.clear("user/42: talk");
  EXPECT_TRUE(again.load("user/42: talk", 10).empty());
  std::filesystem::remove_all(folder);
}
