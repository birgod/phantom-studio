#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

// How an MCP server is reached: a program this machine runs, spoken to over
// its stdin and stdout, or an address spoken to over HTTP (Streamable HTTP).
struct PhMcpEndpoint {
  enum class Transport { Stdio, Http };
  Transport transport = Transport::Stdio;

  // Stdio.
  std::string command;
  std::vector<std::string> arguments;
  std::vector<std::pair<std::string, std::string>> environment;
  std::string workingDirectory;

  // Http: the endpoint's full address ("https://example.com/mcp") and what
  // goes with every request (a token, already filled in).
  std::string url;
  std::vector<std::pair<std::string, std::string>> headers;

  // Seconds a request waits for its answer.
  double timeout = 60;
};

// A tool the server has.
struct PhMcpTool {
  std::string name;
  std::string title;
  std::string description;
  PhArchive inputSchema;
  // The server says it only reads (annotations.readOnlyHint).
  bool readOnly = false;
};

// A client of one MCP server: the tools it has, and calls of them. Blocking,
// any thread, several at once (requests are told apart by id). Connects on
// first use and again after the connection is lost.
class PH_API PhMcpClient {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhMcpClient(PhMcpEndpoint endpoint);
  ~PhMcpClient();

  PhMcpClient(const PhMcpClient &) = delete;
  PhMcpClient &operator=(const PhMcpClient &) = delete;

  const PhMcpEndpoint &endpoint() const;

  // Opens the connection and says hello (initialize), unless it is open.
  // False with `error` saying why.
  bool connect(std::string &error);
  bool connected() const;
  void close();

  // What the server calls itself, once connected.
  std::string serverName() const;
  // Its tools, as last listed: listed again when the server says they
  // changed, or when `refresh`.
  std::vector<PhMcpTool> tools(std::string &error, bool refresh = false);

  // Calls `tool`: the server's answer, {content: [...], structuredContent?,
  // isError?}. Null with `error` when there was none (no connection, timed
  // out, stopped, no such tool). A tool that failed answers, with isError.
  PhArchive call(const std::string &tool, const PhArchive &arguments,
                 std::string &error, std::stop_token stop = {});
};

// What a tool's answer gives, as one value: its structured content when it
// has any, else its text -- read as JSON when it is JSON, a list of texts when
// there are several. Pictures and other blocks are left out.
PH_API PhArchive phMcpResultValue(const PhArchive &result);
// Its text blocks, one after another: what a person reads of it.
PH_API std::string phMcpResultText(const PhArchive &result);
