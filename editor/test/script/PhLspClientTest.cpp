#include "script/PhLspClient.hpp"

#include <serialization/PhArchive.hpp>

#include <QCoreApplication>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#ifdef _WIN32
#include <cstdio>

#include <fcntl.h>
#include <io.h>
#endif

namespace fs = std::filesystem;

namespace {

std::string gProgram;

// A language server that answers every request with an empty object, the
// first after `delay`, and writes what it is told of the project's files to
// `log`, a line each: the type of the change and the file's name.
//
// Its semantic tokens are one variable as long as the document's text. Asked
// about "busy" it is, the first time; about "learn" it says afterwards that it
// has learned more. Each question is a line in `log` too: "asked" and the text.
int serve(const std::string &log, std::chrono::milliseconds delay) {
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  std::ofstream told(log);
  const auto say = [](const std::string &message) {
    std::cout << "Content-Length: " << message.size() << "\r\n\r\n"
              << message << std::flush;
  };
  std::string text;
  bool isBusy = true, hasLearned = false;
  while (std::cin) {
    size_t size = 0;
    for (std::string line; std::getline(std::cin, line) && line != "\r";)
      if (line.starts_with("Content-Length: "))
        size = std::stoul(line.substr(16));
    if (size == 0)
      return 0;
    std::string body(size, '\0');
    std::cin.read(body.data(), static_cast<std::streamsize>(size));
    const PhArchive message = PhArchive::fromJson(body);
    const std::string method = message.value("method", std::string());
    if (method == "exit")
      return 0;
    if (method == "workspace/didChangeWatchedFiles")
      for (const PhArchive &change : message["params"]["changes"].elements()) {
        const std::string uri = change.value("uri", std::string());
        told << change.value("type", 0) << " " << uri.substr(uri.rfind('/') + 1)
             << "\n"
             << std::flush;
      }
    if (method == "textDocument/didOpen")
      text = message["params"]["textDocument"].value("text", std::string());
    if (method == "textDocument/didChange")
      text =
          message["params"]["contentChanges"][0].value("text", std::string());
    if (message.find("id")) {
      std::this_thread::sleep_for(std::exchange(delay, {}));
      const int id = message.value("id", 0);
      if (method == "initialize") {
        say(std::format(
            R"({{"jsonrpc":"2.0","id":{},"result":{{"capabilities":{{"semanticTokensProvider":{{"full":{{"delta":true}},"legend":{{"tokenTypes":["comment","variable"],"tokenModifiers":[]}}}}}}}}}})",
            id));
        continue;
      }
      if (method == "textDocument/semanticTokens/full") {
        told << "asked " << text << "\n" << std::flush;
        if (text == "busy" && std::exchange(isBusy, false))
          say(std::format(
              R"({{"jsonrpc":"2.0","id":{},"error":{{"code":-32801,"message":"content modified"}}}})",
              id));
        else
          say(std::format(
              R"({{"jsonrpc":"2.0","id":{},"result":{{"data":[0,0,{},1,0]}}}})",
              id, text.size()));
        if (text == "learn" && !std::exchange(hasLearned, true))
          say(R"({"jsonrpc":"2.0","id":"r","method":"workspace/semanticTokens/refresh"})");
        continue;
      }
      if (!message.find("method"))
        continue; // the client's answer to the refresh
      const std::string answer =
          std::format(R"({{"jsonrpc":"2.0","id":{},"result":{{}}}})", id);
      say(answer);
    }
  }
  return 0;
}

QString serverCommand(const fs::path &log, int delayMs = 0) {
  return QString::fromStdString(std::format(
      "\"{}\" --serve \"{}\" {}", gProgram, log.generic_string(), delayMs));
}

// Runs the events the client queues until `done`, or a while has passed.
bool waitUntil(const std::function<bool()> &done) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!done() && std::chrono::steady_clock::now() < deadline) {
    QCoreApplication::processEvents();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return done();
}

bool waitUntilServing(const PhLspClient &client) {
  return waitUntil([&] { return client.isRunning(); });
}

std::vector<std::string> linesOf(const fs::path &log) {
  std::ifstream told(log);
  std::vector<std::string> lines;
  for (std::string line; std::getline(told, line);)
    lines.push_back(line);
  return lines;
}

fs::path scratchFolder() {
  const fs::path folder = fs::temp_directory_path() / "PhLspClientTest" /
                          std::to_string(std::random_device{}());
  fs::create_directories(folder);
  return folder;
}

} // namespace

// Catches the UI thread waiting for a server that takes its time to load the
// project.
TEST(PhLspClientTest, StartingDoesNotWaitForTheServerToAnswer) {
  const fs::path folder = scratchFolder();
  PhLspClient client;
  int readies = 0;
  QObject::connect(&client, &PhLspClient::ready, [&] { ++readies; });

  const auto before = std::chrono::steady_clock::now();
  ASSERT_TRUE(client.start(serverCommand(folder / "told.txt", 1500),
                           QString::fromStdString(folder.string()), "go"));
  EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(1));
  EXPECT_FALSE(client.isRunning());
  EXPECT_TRUE(client.isServing(serverCommand(folder / "told.txt", 1500),
                               QString::fromStdString(folder.string())));

  EXPECT_TRUE(waitUntilServing(client));
  EXPECT_EQ(readies, 1);
  client.stop();
  std::error_code ec;
  fs::remove_all(folder, ec);
}

TEST(PhLspClientTest, AStartStoppedBeforeTheAnswerNeverServes) {
  const fs::path folder = scratchFolder();
  PhLspClient client;
  int readies = 0;
  QObject::connect(&client, &PhLspClient::ready, [&] { ++readies; });
  ASSERT_TRUE(client.start(serverCommand(folder / "told.txt", 300),
                           QString::fromStdString(folder.string()), "go"));
  client.stop();

  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while (std::chrono::steady_clock::now() < until) {
    QCoreApplication::processEvents();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_EQ(readies, 0);
  EXPECT_FALSE(client.isRunning());
  std::error_code ec;
  fs::remove_all(folder, ec);
}

TEST(PhLspClientTest, TheServerHearsWhichOfTheProjectsFilesChanged) {
  const fs::path folder = scratchFolder();
  const fs::path log = folder / "told.txt";
  const std::string manifest = (folder / "go.mod").string();
  const std::string script = (folder / "spin.go").string();
  std::ofstream(manifest) << "module project\n";
  std::ofstream(script) << "package scripts\n";

  PhLspClient client;
  ASSERT_TRUE(client.start(serverCommand(log),
                           QString::fromStdString(folder.string()), "go"));
  ASSERT_TRUE(waitUntilServing(client));

  client.setProjectFiles({manifest, script});
  client.setProjectFiles({manifest, script}); // nothing new
  fs::last_write_time(script,
                      fs::last_write_time(script) + std::chrono::seconds(2));
  client.setProjectFiles({manifest, script});
  client.setProjectFiles({script});
  client.stop(); // the server has read it all once it answers

  EXPECT_EQ(linesOf(log), (std::vector<std::string>{"1 go.mod", "1 spin.go",
                                                    "2 spin.go", "3 go.mod"}));
  std::error_code ec;
  fs::remove_all(folder, ec);
}

// What the server says of an open document, as the lengths of its answers.
class PhLspTokensTest : public ::testing::Test {
protected:
  void SetUp() override {
    ASSERT_TRUE(client.start(serverCommand(log),
                             QString::fromStdString(folder.string()), "go"));
    ASSERT_TRUE(waitUntilServing(client));
    QObject::connect(&client, &PhLspClient::semanticTokensChanged,
                     [this](const QString &path, const PhCodeTokens &tokens) {
                       EXPECT_EQ(path, file);
                       ASSERT_EQ(tokens.lines.size(), 1);
                       ASSERT_EQ(tokens.lines[0].size(), 1);
                       EXPECT_EQ(tokens.lines[0][0].kind,
                                 PhCodeToken::Kind::Variable);
                       heard.push_back(tokens.lines[0][0].length);
                     });
  }
  void TearDown() override {
    client.stop();
    std::error_code ec;
    fs::remove_all(folder, ec);
  }

  const fs::path folder = scratchFolder();
  const fs::path log = folder / "told.txt";
  const QString file = QString::fromStdString((folder / "a.go").string());
  std::vector<int> heard;
  PhLspClient client;
};

TEST_F(PhLspTokensTest, AnOpenDocumentsTokensCome) {
  client.openDocument(file, "go", "one");
  ASSERT_TRUE(waitUntil([&] { return heard.size() == 1; }));
  // Typed in one go: asked about once, as it came out.
  client.changeDocument(file, "one t");
  client.changeDocument(file, "one tw");
  client.changeDocument(file, "one two");
  ASSERT_TRUE(waitUntil([&] { return heard.size() == 2; }));
  EXPECT_EQ(heard, (std::vector<int>{3, 7}));
  EXPECT_EQ(linesOf(log),
            (std::vector<std::string>{"asked one", "asked one two"}));
}

TEST_F(PhLspTokensTest, ABusyServerIsAskedAgain) {
  client.openDocument(file, "go", "busy");
  EXPECT_TRUE(waitUntil([&] { return heard.size() == 1; }));
  EXPECT_EQ(linesOf(log),
            (std::vector<std::string>{"asked busy", "asked busy"}));
}

TEST_F(PhLspTokensTest, AServerThatLearnedMoreIsAskedAgain) {
  client.openDocument(file, "go", "learn");
  EXPECT_TRUE(waitUntil([&] { return heard.size() == 2; }));
}

TEST_F(PhLspTokensTest, AClosedDocumentIsNotAskedAbout) {
  client.openDocument(file, "go", "one");
  client.closeDocument(file);
  client.changeDocument(file, "one two");
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
  waitUntil([&] { return std::chrono::steady_clock::now() > until; });
  EXPECT_TRUE(heard.empty());
  EXPECT_TRUE(linesOf(log).empty());
}

int main(int argc, char **argv) {
  if (argc == 4 && std::string(argv[1]) == "--serve")
    return serve(argv[2], std::chrono::milliseconds(std::stoi(argv[3])));
  gProgram = fs::absolute(argv[0]).generic_string();
  QCoreApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
