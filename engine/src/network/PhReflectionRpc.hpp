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
//   reflect.call      { object|type, method, args:[], kwargs:{} } -> result
//   reflect.get       { object, property }             -> value
//   reflect.set       { object, property, value }      -> bool
//   reflect.getMany   { object, properties?:[] }       -> { property: value }
//   reflect.setMany   { object, values:{} }            -> bool
//   reflect.describeObject { object }        -> { type, methods, properties }
//   reflect.describe  { type }              -> { methods, properties }
//   reflect.listTypes { base?, constructibleOnly?, includeAbstract?,
//                       includeEnums? }     -> [type names]
//   reflect.listEnums {}                    -> [enum names]
//   reflect.describeEnum { enum }           -> { values }
//
// Values map to JSON; object references use { "$ref": "<object id>" }.
// JSON arrays/objects are exposed as vector<PhVariant>/map<string, PhVariant>.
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
  static Json getProperties(const Json &params);  // { object, properties }
  static Json setProperties(const Json &params);  // { object, values }
  static Json describeObject(const Json &params); // { object }
  static Json describe(const Json &params);       // { type }
  static Json listTypes(const Json &params = {});
  static Json listEnums(const Json &params = {});
  static Json describeEnum(const Json &params); // { enum }
  static Json listModules(const Json &params = {});
  static Json describeModule(const Json &params); // { module }
  static Json getConstant(const Json &params);    // { module, name }
  static Json callFunction(const Json &params);   // { module, function, args }

  static Json toJson(const PhVariant &value);
  static PhVariant fromJson(const Json &value);
};
