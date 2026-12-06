#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Serves HTTP on a port/path: outputs the latest request (body/path/method) and
// replies with the current response value -- a value for others to read. The
// reply body is the "response" input when non-empty, otherwise the
// "responseBody" property. Handles a single route across GET/POST/PUT/DELETE;
// other routes (another node's, a webhook's) may share the port. Out "error":
// why the route cannot be served.
class PH_API PhHttpServerNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhHttpServerNode();
  ~PhHttpServerNode() override;

  int port() const;
  void setPort(int port);
  const std::string &path() const;
  void setPath(const std::string &path);
  int status() const;
  void setStatus(int status);
  const std::string &contentType() const;
  void setContentType(const std::string &contentType);
  const std::string &responseBody() const;
  void setResponseBody(const std::string &body);

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};
