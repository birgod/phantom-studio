#pragma once

#include "ai/PhMcpClient.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

class PhOAuth2Resource;

// How Phantom reaches an MCP server.
enum class PhMcpTransport {
  Stdio, // a program this machine runs (npx, uvx, a binary)
  Http,  // an address (Streamable HTTP)
};

// Another program's tools, by MCP, as a project asset: an MCP Tools node
// gives them to an Agent, an MCP Call node calls one. The connection is made
// on first use and kept while the asset is loaded -- a server this machine
// runs keeps running -- and made again when a setting changes or it is lost.
//
// No secret is here: `credential` names the one sent as the bearer token,
// `secretEnvironment` the ones a program is given, `oauth` an account.
class PH_API PhMcpConnectionResource : public PhResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhMcpConnectionResource();
  ~PhMcpConnectionResource() override;

  PhMcpTransport getTransport() const;
  void setTransport(PhMcpTransport transport);
  std::string getCommand() const;
  void setCommand(const std::string &command);
  std::vector<std::string> getArguments() const;
  void setArguments(const std::vector<std::string> &arguments);
  std::map<std::string, std::string> getEnvironment() const;
  void setEnvironment(const std::map<std::string, std::string> &environment);
  // Variable -> name of the secret it is set to.
  std::map<std::string, std::string> getSecretEnvironment() const;
  void setSecretEnvironment(const std::map<std::string, std::string> &secrets);
  std::string getWorkingDirectory() const;
  void setWorkingDirectory(const std::string &directory);
  std::string getUrl() const;
  void setUrl(const std::string &url);
  std::map<std::string, std::string> getHeaders() const;
  void setHeaders(const std::map<std::string, std::string> &headers);
  std::string getCredential() const;
  void setCredential(const std::string &credential);
  PhRef<PhOAuth2Resource> getOAuth() const;
  void setOAuth(PhRef<PhOAuth2Resource> oauth);
  // The tools it may use; empty: all the server has.
  std::vector<std::string> getAllowedTools() const;
  void setAllowedTools(const std::vector<std::string> &tools);
  double getTimeout() const;
  void setTimeout(double seconds);
  PhDiagnostic getStatus() const;

  // The client as the settings are now, connected; null with `error`. Any
  // thread; blocks while it connects.
  std::shared_ptr<PhMcpClient> client(std::string &error);
  // The tools it may use, as the server lists them. Any thread.
  std::vector<PhMcpTool> tools(std::string &error);
  bool allows(const std::string &tool) const;
  // The names, as last listed, for a list to choose from: listed in the
  // background when not known yet.
  std::string getToolChoicesStr();
  // The same, only those allowed: what a node may choose from.
  std::string allowedToolChoices();

  // Connects, lists the tools and says how it went (JSON: ok, server, tools,
  // error): the status button.
  std::string test();
  // For scripts and the MCP tools: calls `tool` with `arguments` (a JSON
  // object) and gives its answer (JSON: the server's, or {error}).
  std::string callTool(const std::string &tool, const std::string &arguments);

protected:
  void onUnload() override;
};
