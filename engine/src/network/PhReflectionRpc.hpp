#pragma once

#include "PhApi.hpp"
#include <nlohmann/json.hpp>

class PhJsonRpcPeer;
class PhPropertyInfo;
class PhTypeInfo;
class PhVariant;

// Exposes the engine's reflection over JSON-RPC: invoke reflected methods, get/
// set properties, and introspect types on anything live. Built on PhJsonRpcPeer
// so it shares one dispatch/transport with the rest of the RPC stack and works
// over stdio/HTTP/WebSocket alike.
//
// A target is addressed as { object: <id> } -- a live object, or an asset,
// opened on demand -- or { subsystem: <type name> }, an engine service such as
// SceneServer.
//
// Registered methods:
//   reflect.call      { object|subsystem|type, method, args:[], kwargs:{} }
//   reflect.get       { object|subsystem, property }             -> value
//   reflect.set       { object|subsystem, property, value }      -> bool
//   reflect.getMany   { object|subsystem, properties?:[] }  -> { name: value }
//   reflect.setMany   { object|subsystem, values:{} }            -> bool
//   reflect.describeObject { object|subsystem } -> { methods, properties }
//   reflect.describe  { type }              -> { methods, properties }
//   reflect.listTypes { base?, constructibleOnly?, includeAbstract?,
//                       includeEnums? }     -> [type names]
//   reflect.listEnums {}                    -> [enum names]
//   reflect.describeEnum { enum }           -> { values }
//
// Values map to JSON; object references use { "$ref": "<object id>" }. Enum
// properties read as their names. A PhMeta::Secret property never leaves: it
// reads as "<set>" / "<unset>" and refuses writes.
// Reflected value types (Vector3f, Quaternionf, Color, ...) are objects of
// their fields ({ "x": 1, "y": 2, "z": 3 }); containers are arrays / objects.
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

  // Build an instance from { args?: [], kwargs?: {} }, coercing each argument
  // to the constructor's declared type (an id becomes the object it names).
  // Throws PhJsonRpcPeer::Error when nothing matches.
  static PhVariant createInstance(PhTypeInfo &type, const Json &params);

  static Json toJson(const PhVariant &value);
  // What `property` holds on `owner`, as a caller outside the process may see
  // it: enum values by name, a secret only as whether it is set.
  static Json toJson(const PhPropertyInfo &property, void *owner);
  // Untyped: JSON arrays/objects become vector<PhVariant>/map<string,
  // PhVariant>.
  static PhVariant fromJson(const Json &value);
  // The value to assign to `property` of `owner`. Enums accept names, value
  // types accept an object of any subset of their fields (the rest keep the
  // current value). Throws PhJsonRpcPeer::Error on a field the type lacks.
  static PhVariant fromJson(const Json &value, PhPropertyInfo &property,
                            void *owner);
};
