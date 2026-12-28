#pragma once

#include "reflection/PhApi.hpp"
#include "serialization/PhArchive.hpp"

#include <functional>

class PhImage;
class PhJsonRpcPeer;
class PhParameterInfo;
class PhPropertyInfo;
class PhTypeInfo;
class PhVariant;

// Exposes the engine's reflection over JSON-RPC: invoke reflected methods, get/
// set properties, and introspect types on anything live. Built on PhJsonRpcPeer
// so it shares one dispatch/transport with the rest of the RPC stack and works
// over stdio/HTTP/WebSocket alike.
//
// A target is addressed as { object: <id> } -- a live object, or an asset,
// opened on demand --, { subsystem: <type name> }, an engine service such as
// SceneServer, or { settings: <section> }, one settings section. A section is
// written through its server, so the value is applied and its file saved.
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
// An image is a PNG, { "$image": { mimeType, width, height, data } }, unless
// the carrier takes pictures its own way (ScopedImageSink); a tensor is its
// shape and statistics, { "$tensor": { shape, dtype, min, max, mean, first } }.
class PH_API PhReflectionRpc {
public:
  using Json = PhArchive;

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

  // A signal of a target, heard into a queue a caller drains: how a caller
  // that can only ask (an MCP client) learns what the engine tells.
  // { object|subsystem, signal } -> { watch, signal, eventType }.
  static Json watchSignal(const Json &params);
  // What the watch heard since it was last asked, oldest first, and how many
  // were let go when more came than it holds. With wait_ms, waits up to that
  // long (30 s at most) for the first. Safe on any thread: it does not need
  // the engine's. { watch, wait_ms? } -> { events: [...], dropped }.
  static Json watchedEvents(const Json &params);
  // { watch } -> true. A watch nobody asks about for ten minutes goes alone.
  static Json unwatchSignal(const Json &params);
  // Every watch, for a server going down: nothing it set up stays connected.
  static void unwatchAll();

  // Whether a callMethod with these params only reads: the method it names is
  // marked PhMeta::ReadOnly. False when the target or method cannot be told
  // without side effects. Opens nothing.
  static bool isReadOnlyCall(const Json &params);
  // Whether it names a method marked PhMeta::ChangesProject. Opens nothing.
  static bool isProjectCall(const Json &params);
  // Whether it names a method marked PhMeta::Waits, which runs on the caller's
  // thread. Never one of an object: that may go while it waits.
  static bool isWaitingCall(const Json &params);
  // A loose value -- a string, a number, a list -- as what a parameter takes:
  // an enum by its name, an object by its id. Throws PhJsonRpcPeer::Error or a
  // std::exception when it cannot be one.
  static PhVariant toArgument(const PhVariant &value,
                              const PhParameterInfo &parameter);

  // Build an instance from { args?: [], kwargs?: {} }, coercing each argument
  // to the constructor's declared type (an id becomes the object it names).
  // Throws PhJsonRpcPeer::Error when nothing matches.
  static PhVariant createInstance(PhTypeInfo &type, const Json &params);

  static Json toJson(const PhVariant &value);

  // A picture as PNG: { mimeType, width, height, data: <base64> }, converted
  // from any pixel format that has an RGBA8 form and shrunk so its longest side
  // is at most `longestSide` (0 keeps its size).
  static Json encodeImage(const PhImage &image, int longestSide = 0);

  // While alive, every image toJson meets on this thread becomes what `sink`
  // returns instead of an inline PNG -- how MCP sends them as image blocks
  // beside the text. Thread-local, so install it on the thread that converts.
  class PH_API ScopedImageSink {
  public:
    using Sink = std::function<Json(const PhImage &)>;
    explicit ScopedImageSink(Sink sink);
    ~ScopedImageSink();
    ScopedImageSink(const ScopedImageSink &) = delete;
    ScopedImageSink &operator=(const ScopedImageSink &) = delete;

  private:
    Sink _previous;
  };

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
