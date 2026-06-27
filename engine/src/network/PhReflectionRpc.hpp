#pragma once

#include "PhApi.hpp"
#include <nlohmann/json.hpp>

class PhJsonRpcPeer;
class PhVariant;

// Exposes the engine's reflection over JSON-RPC: invoke reflected methods, get/
// set properties, and introspect types on any live object (addressed by id via
// PhObjectRegistry). Built on PhJsonRpcPeer so it shares one dispatch/transport
// with the rest of the RPC stack and works over stdio/HTTP/WebSocket alike.
//
// Registered methods:
//   reflect.call      { object|type, method, args:[] } -> result
//   reflect.get       { object, property }             -> value
//   reflect.set       { object, property, value }      -> bool
//   reflect.describe  { type }              -> { methods, properties }
//   reflect.listTypes {}                    -> [type names]
//
// Values map to JSON; object references use { "$ref": "<object id>" }.
class PH_API PhReflectionRpc {
public:
  using Json = nlohmann::json;

  static void install(PhJsonRpcPeer &peer);

  // The dispatch logic behind the reflect.* methods, exposed so other surfaces
  // (MCP tool catalog, scripting) can reuse it without a JSON-RPC peer. Each
  // throws PhJsonRpcPeer::Error on failure, mirroring the registered methods.
  static Json callMethod(const Json &params);  // { object|type, method, args }
  static Json getProperty(const Json &params); // { object, property }
  static Json setProperty(const Json &params); // { object, property, value }
  static Json describe(const Json &params);    // { type }
  static Json listTypes(const Json &params = {});

  static Json toJson(const PhVariant &value);
  static PhVariant fromJson(const Json &value);
};
