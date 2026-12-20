#include "PhPythonDomain.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scripting/PhScriptInstance.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptType.hpp>
#include "PhPythonBindings.hpp"

#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <source_location>
#include <vector>

#include <pybind11/embed.h>
#include <pybind11/pybind11.h>

namespace py = pybind11;

namespace {

// Files the domain has run a module as. A traceback frame in one of these is
// the script's; any other (the standard library, a package) is not. Only
// touched with the GIL held.
std::set<std::string> &scriptRunFiles() {
  static std::set<std::string> files;
  return files;
}

// The file a module runs as. Tracebacks name it, which is what lets a failure
// point back into the script.
std::string runFileNameOf(const PhScriptModuleSource &source) {
  return source.path.empty()
             ? "<" + source.id + ">"
             : PhFilePath::toUtf8(PhFilePath::resolve(source.path));
}

struct ScriptPlace {
  std::string file;
  int line = 0;
};

// Where a Python failure happened in the project's own code: a SyntaxError's
// position, or the innermost traceback frame in a script the domain ran.
// Empty when there is no such place (the failure is in the standard library, or
// was not a Python error at all). `sourceFile` names the file for a SyntaxError
// raised while parsing text that was never given one.
ScriptPlace scriptPlaceOf(const std::exception &e,
                          const std::string &sourceFile = {}) {
  const auto *error = dynamic_cast<const py::error_already_set *>(&e);
  if (!error)
    return {};

  if (py::isinstance(error->value(), py::handle(PyExc_SyntaxError))) {
    py::object value = error->value();
    std::string file = sourceFile;
    if (py::object named = value.attr("filename");
        py::isinstance<py::str>(named))
      if (std::string text = named.cast<std::string>(); !text.starts_with("<"))
        file = text;
    py::object line = value.attr("lineno");
    if (!file.empty() && py::isinstance<py::int_>(line))
      return {file, line.cast<int>()};
  }

  ScriptPlace place;
  for (py::object tb = error->trace(); tb && !tb.is_none();
       tb = tb.attr("tb_next")) {
    const std::string file = tb.attr("tb_frame")
                                 .attr("f_code")
                                 .attr("co_filename")
                                 .cast<std::string>();
    if (scriptRunFiles().contains(file))
      place = {file, tb.attr("tb_lineno").cast<int>()};
  }
  return place;
}

// Logs a script failure at the script's line when it has one, and at the
// calling line otherwise. The GIL must be held.
void logScriptError(
    const std::exception &e, const std::string &message,
    const std::string &sourceFile = {},
    std::source_location caller = std::source_location::current()) {
  const ScriptPlace place = scriptPlaceOf(e, sourceFile);
  if (!place.file.empty())
    PhLog::logAt(PhLog::Level::Error, place.file, place.line, message);
  else
    PhLog::logAt(PhLog::Level::Error, caller.file_name(),
                 static_cast<int>(caller.line()), message);
}

// A user class is "scriptable" when some class in its MRO is one of the
// generated engine classes. Those carry the reflected type's own name, so the
// declared base falls out of the walk.
std::string engineBaseOf(const py::object &cls) {
  py::object mro = cls.attr("__mro__");
  for (const py::handle &entry : mro) {
    if (entry.ptr() == cls.ptr())
      continue;
    // What the engine calls it, which the binding puts on the class. Never its
    // Python name: a bound class is PhComponent3d and the type it stands for is
    // Component3d, and reading the prefix back off would be the naming rule
    // written a second time, in the one place that must not disagree with it.
    if (!py::hasattr(entry, "_cpp_type"))
      continue;
    const std::string name = entry.attr("_cpp_type").cast<std::string>();
    if (PhTypeRegistry::findType(name))
      return name;
  }
  return {};
}

// The engine's name for a class a script named. The binding spells every
// reflected type Ph<name>; a script writes what it sees.
std::string engineNameOf(const std::string &pythonName) {
  return pythonName.starts_with("Ph") ? pythonName.substr(2) : pythonName;
}

// The engine's name for a type a script annotated with. Python's own names for
// the primitives are not the engine's, and everything else is the vendor prefix
// away.
std::string engineTypeNameOf(const std::string &annotated) {
  static const std::map<std::string, std::string> builtins = {
      {"float", "double"}, {"int", "int"}, {"bool", "bool"}, {"str", "string"}};
  const auto it = builtins.find(annotated);
  return it == builtins.end() ? engineNameOf(annotated) : it->second;
}

PhVariant valueOfDeclaredType(const std::string &declared,
                              const py::object &literal, PhTypeInfo *&type);

// What a described container holds, in the engine's spelling. Empty when the
// annotation said nothing, which is a container of anything.
std::string elementTypeName(const py::dict &member) {
  if (!member.contains("elementType"))
    return {};
  const std::string annotated = member["elementType"].cast<std::string>();
  return annotated.empty() ? std::string() : engineTypeNameOf(annotated);
}

// A list or dict literal, as the engine holds one: a run of variants, or a run
// of them keyed by text. Elements that are themselves values (a
// list[PhVector2f] written as pairs of numbers) are built the way a lone one
// is.
PhVariant containerOfLiteral(const py::object &literal, bool keyed,
                             const std::string &elementType) {
  // A container of object references holds ids, so an element written as None
  // is an empty id rather than an empty value: the row is a picker with nothing
  // picked yet, and a null of some other shape is not something it can fill in.
  const bool references = phIsScriptReferenceType(
      elementType.empty() ? nullptr : PhTypeRegistry::findType(elementType));

  const auto element = [&](const py::object &item) -> PhVariant {
    if (references)
      return PhVariant(item.is_none() ? std::string()
                                      : py::str(item).cast<std::string>());
    PhTypeInfo *type = nullptr;
    if (!elementType.empty() && !item.is_none()) {
      PhVariant built = valueOfDeclaredType(elementType, item, type);
      if (type)
        return built;
    }
    return PhPythonBindings::toPhVariant(item);
  };

  if (keyed) {
    auto entries = std::make_shared<std::map<std::string, PhVariant>>();
    if (py::isinstance<py::dict>(literal))
      for (const auto &[key, value] : literal.cast<py::dict>())
        entries->emplace(py::str(key).cast<std::string>(),
                         element(py::reinterpret_borrow<py::object>(value)));
    return PhVariant(std::move(entries));
  }

  auto values = std::make_shared<std::vector<PhVariant>>();
  if (py::isinstance<py::list>(literal) || py::isinstance<py::tuple>(literal))
    for (const py::handle &item : literal)
      values->push_back(element(py::reinterpret_borrow<py::object>(item)));
  return PhVariant(std::move(values));
}

// An engine value written as the numbers that make it:
//
//     vec: PhVector2f = [1.0, 2.0]
//     vec: PhVector2f = PhVector2f(1.0, 2.0)
//
// Both arrive here as the type the script named and the literals it gave. A
// scalar never comes this way -- a float is a float and needs no annotation to
// say so -- so this is only asked when the literal cannot be a value on its
// own.
PhVariant valueOfDeclaredType(const std::string &declared,
                              const py::object &literal, PhTypeInfo *&type) {
  PhTypeInfo *engineType = PhTypeRegistry::findType(engineNameOf(declared));
  if (!engineType || engineType->constructorCount() == 0)
    return {};

  std::vector<PhVariant> arguments;
  if (py::isinstance<py::list>(literal) || py::isinstance<py::tuple>(literal))
    for (const py::handle &element : literal)
      arguments.push_back(PhPythonBindings::toPhVariant(
          py::reinterpret_borrow<py::object>(element)));
  else
    arguments.push_back(PhPythonBindings::toPhVariant(literal));

  PhVariant created = engineType->create(arguments);
  if (!created.isValid())
    return {};
  type = engineType;
  return created;
}

// The reflected type of an exported member, taken from its default value.
// Requiring a default is deliberate: it is what the property panel shows before
// the object runs, and what serialization diffs against.
PhTypeInfo *typeOfDefault(const py::object &value) {
  if (py::isinstance<py::bool_>(value))
    return PhTypeRegistry::getType<bool>();
  if (py::isinstance<py::int_>(value))
    return PhTypeRegistry::getType<int64_t>();
  if (py::isinstance<py::float_>(value))
    return PhTypeRegistry::getType<double>();
  if (py::isinstance<py::str>(value))
    return PhTypeRegistry::getType<std::string>();
  return nullptr;
}

// The classes a script defines, read out of its syntax tree.
//
// `ast` is Python's own parser, so this understands exactly the language the
// interpreter does -- and parsing runs none of it. Only the shape the editor
// needs comes back: what the classes are called, what they extend, which
// members are exported and what methods exist.
py::object describerFunction() {
  static py::object describe;
  if (!describe.is_none() && describe)
    return describe;

  py::dict globals;
  globals["__builtins__"] = py::module_::import("builtins");
  py::exec(R"PY(
import ast


def _dotted_name(node):
    # Foo, PhantomEngine.Math.Foo -> Foo. Which module a name was imported from is
    # the script author's business; the engine knows the type by one name.
    if isinstance(node, ast.Name):
        return node.id
    if isinstance(node, ast.Attribute):
        return node.attr
    return None


def _is_none(node):
    return isinstance(node, ast.Constant) and node.value is None


def _type_name(node):
    # PhObject | None, Optional[PhObject] -> PhObject. A member the editor
    # fills in is empty until it does, and saying so is how the annotation
    # stays true -- so the form a type checker asks for has to be the form
    # this understands.
    if isinstance(node, ast.BinOp) and isinstance(node.op, ast.BitOr):
        named = [side for side in (node.left, node.right) if not _is_none(side)]
        # int | str is neither: there is no one type to say.
        return _type_name(named[0]) if len(named) == 1 else None
    if isinstance(node, ast.Subscript) and _dotted_name(node.value) == "Optional":
        return _type_name(node.slice)
    return _dotted_name(node)


def _element_value(node):
    # A literal, or a constructor call read as its arguments: the element type
    # is already known from the annotation, so PhVector2f(1.0, 2.0) is the pair
    # of numbers and PhVector2f() is none at all. Raises like literal_eval does
    # when it is neither.
    if isinstance(node, ast.Call):
        return [ast.literal_eval(argument) for argument in node.args]
    return ast.literal_eval(node)


def _container_value(node):
    # [PhVector2f(1, 2), ...] and {"a": PhVector2f(1, 2)} element by element,
    # because literal_eval takes the whole thing or nothing.
    if isinstance(node, (ast.List, ast.Tuple)):
        return [_element_value(item) for item in node.elts]
    if isinstance(node, ast.Dict):
        return {ast.literal_eval(k): _element_value(v)
                for k, v in zip(node.keys, node.values)}
    return _element_value(node)


def _container_of(node):
    # list[float] / dict[str, PhVector2f] -> ("list", "float", None) and
    # ("dict", "PhVector2f", "str"). What a container holds cannot be read off
    # the literal: [] is [] and [1.0] could be anything.
    if not isinstance(node, ast.Subscript):
        return None
    kind = _dotted_name(node.value)
    if kind is None:
        return None
    kind = kind.lower()
    if kind not in ("list", "dict"):
        return None
    index = node.slice
    if kind == "list":
        return (kind, _type_name(index), None)
    if isinstance(index, ast.Tuple) and len(index.elts) == 2:
        return (kind, _type_name(index.elts[1]), _type_name(index.elts[0]))
    return None


def _enum_bases(node):
    # The enum machinery a class asked for. IntEnum and IntFlag are Enum with
    # int members; StrEnum is not, and falls out below when its values are read.
    return [b for b in (_dotted_name(base) for base in node.bases)
            if b in ("Enum", "IntEnum", "Flag", "IntFlag")]


def _enum_values(node):
    # SPRING = 1 / SPRING = auto(). None when a member is not an integer: the
    # engine stores an enum as a number, and offering a dropdown that could not
    # hold what the script says would be worse than offering none.
    values = []
    following = 1
    for item in node.body:
        if not isinstance(item, ast.Assign) or len(item.targets) != 1:
            continue
        target = item.targets[0]
        if not isinstance(target, ast.Name) or target.id.startswith("_"):
            continue
        if isinstance(item.value, ast.Call) and _dotted_name(item.value.func) == "auto":
            value = following
        else:
            try:
                value = ast.literal_eval(item.value)
            except Exception:
                return None
            if not isinstance(value, int):
                return None
        values.append({"name": target.id, "value": value})
        following = value + 1
    return values


def _enum_member(node, enums):
    # Season.SPRING -> the number behind it. Written this way because it is how
    # Python spells an enum value, and literal_eval cannot follow a name.
    if not isinstance(node, ast.Attribute) or not isinstance(node.value, ast.Name):
        return None
    for value in enums.get(node.value.id, ()):
        if value["name"] == node.attr:
            return value["value"]
    return None


def _annotated(node):
    # What a parameter or a return is annotated with. "" when the script did not
    # say, and "None" for a method that says it returns nothing.
    if node is None:
        return {"type": ""}
    if _is_none(node):
        return {"type": "None"}
    container = _container_of(node)
    if container:
        return {"type": container[0], "elementType": container[1] or ""}
    return {"type": _type_name(node) or ""}


def _parameter(argument, default, enums):
    described = {"name": argument.arg, **_annotated(argument.annotation)}
    if default is None:
        return described
    member = _enum_member(default, enums)
    if member is not None:
        described["default"] = member
        described["type"] = default.value.id
        return described
    if isinstance(default, ast.Call):
        # PhVector2f(1.0, 2.0) says the type too. Anything else is a call whose
        # answer is only known by making it.
        called = _dotted_name(default.func) or ""
        described["type"] = described["type"] or called
        if described["type"] != called:
            return described
    try:
        value = _container_value(default)
    except Exception:
        return described
    if described["type"] == "float" and type(value) is int:
        value = float(value)
    described["default"] = value
    return described


def _method(node, enums):
    # None when what the class holds under the name is not something to call.
    decorators = {_dotted_name(d) for d in node.decorator_list}
    if decorators & {"property", "cached_property", "setter", "deleter"}:
        return None
    arguments = node.args.posonlyargs + node.args.args
    defaults = node.args.defaults
    defaults = [None] * (len(arguments) - len(defaults)) + defaults
    described = [_parameter(a, d, enums) for a, d in zip(arguments, defaults)]
    # self is the object, not a parameter the engine passes.
    if "staticmethod" not in decorators:
        described = described[1:]
    return {
        "name": node.name,
        "description": ast.get_docstring(node) or "",
        "parameters": described,
        "returns": _annotated(node.returns),
    }


def _is_export_call(node):
    # export(...), ph.export(...), PhantomEngine.export(...) -- the name is what
    # marks it, since the module it came from is a matter of taste.
    if not isinstance(node, ast.Call):
        return False
    if isinstance(node.func, ast.Name):
        return node.func.id == "export"
    if isinstance(node.func, ast.Attribute):
        return node.func.attr == "export"
    return False


def _port_call(node):
    # input_port(...) / output_port(...) -- the verb is what makes a member a
    # pin instead of state. Read like export(), never called: the arguments are
    # literals and the tree already holds them.
    if not isinstance(node, ast.Call):
        return None
    if isinstance(node.func, ast.Name):
        name = node.func.id
    elif isinstance(node.func, ast.Attribute):
        name = node.func.attr
    else:
        return None
    return name if name in ("input_port", "output_port") else None


def _signal(target, annotation, value):
    # landed: PhSignal[float] = signal("What it says.") -- read like a pin. What
    # it carries is what the annotation is of.
    if not isinstance(value, ast.Call) or _dotted_name(value.func) != "signal":
        return None
    said = value.args[0] if value.args else next(
        (word.value for word in value.keywords if word.arg == "description"),
        None)
    # PhSignal alone, PhSignal[None] and PhSignal[()] all carry nothing.
    event = annotation.slice if isinstance(annotation, ast.Subscript) else None
    nothing = (event is None
               or isinstance(event, ast.Constant) and event.value is None
               or isinstance(event, ast.Tuple) and not event.elts)
    return {
        "name": target,
        "description": (said.value if isinstance(said, ast.Constant)
                        and isinstance(said.value, str) else ""),
        "type": "void" if nothing else _annotated(event)["type"],
    }


def phantom_describe_script(code):
    body = ast.parse(code).body

    # Enums first: a member annotated with one is described as the number
    # behind its member, and that cannot be read without knowing the enum.
    enums = {}
    for node in body:
        if not isinstance(node, ast.ClassDef) or not _enum_bases(node):
            continue
        values = _enum_values(node)
        if values:
            enums[node.name] = values

    classes = []
    for node in body:
        if not isinstance(node, ast.ClassDef) or _enum_bases(node):
            continue

        bases = []
        for base in node.bases:
            if isinstance(base, ast.Name):
                bases.append(base.id)
            elif isinstance(base, ast.Attribute):
                bases.append(base.attr)   # PhantomEngine.PhComponent3d -> PhComponent3d

        properties = []
        methods = []
        signals = []
        ports = []
        for item in node.body:
            if isinstance(item, (ast.FunctionDef, ast.AsyncFunctionDef)):
                if not item.name.startswith("_"):
                    method = _method(item, enums)
                    if method:
                        methods.append(method)
                continue

            # An exported member is a class-level assignment with a value the
            # editor can show. A name that cannot be evaluated without running
            # anything is left as ordinary script state.
            targets = []
            declared = None
            container = None
            if isinstance(item, ast.AnnAssign) and isinstance(item.target, ast.Name):
                targets = [item.target.id]
                # vec: PhVector2f = [1.0, 2.0] -- the annotation is what says
                # which engine type those numbers are. Nothing else could: a
                # list of two floats is a list of two floats.
                declared = _type_name(item.annotation)
                container = _container_of(item.annotation)
            elif isinstance(item, ast.Assign):
                targets = [t.id for t in item.targets if isinstance(t, ast.Name)]
            if not targets or item.value is None:
                continue

            signal = _signal(targets[0], getattr(item, "annotation", None),
                             item.value)
            if signal:
                signals.append(signal)
                continue

            # a: float = input_port(0.0) -- a pin, not a member the scene
            # saves. The annotation says what flows through it, the argument
            # what an unconnected one reads as.
            direction = _port_call(item.value)
            if direction:
                keywords = {}
                for keyword in item.value.keywords:
                    if keyword.arg is None:
                        continue
                    try:
                        keywords[keyword.arg] = ast.literal_eval(keyword.value)
                    except Exception:
                        pass
                try:
                    default = (ast.literal_eval(item.value.args[0])
                               if item.value.args else None)
                except Exception:
                    default = None
                for name in targets:
                    ports.append({
                        "name": name,
                        "output": direction == "output_port",
                        "type": declared or "",
                        "default": default,
                        "dataType": keywords.get("type", ""),
                    })
                continue

            # export(90.0, min=0, max=180) says the same thing as a bare value,
            # plus what the editor should do with it. Read, never called: the
            # keywords are literals and the tree already holds them.
            value = item.value
            meta = {}
            explicit = _is_export_call(value)
            if explicit:
                if not value.args:
                    continue
                for keyword in value.keywords:
                    if keyword.arg is None:
                        continue
                    try:
                        meta[keyword.arg] = ast.literal_eval(keyword.value)
                    except Exception:
                        pass
                value = value.args[0]

            # test: Season = Season.SPRING -- the number behind the member. The
            # engine stores an enum as its value; which enum it is comes from
            # the annotation, and the panel turns it back into a dropdown.
            member = _enum_member(value, enums)
            if member is not None:
                default = member
                # The enum the member came from, which says it outright --
                # there is no annotation to disagree with.
                declared = value.value.id
            # PhVector2f(1.0, 2.0) says the type and the numbers in one go.
            # Read, never called: describing a script runs none of it, so the
            # arguments have to be literals and the name has to be the type.
            elif isinstance(value, ast.Call):
                called = _dotted_name(value.func)
                try:
                    arguments = [ast.literal_eval(a) for a in value.args]
                except Exception:
                    continue
                if not called:
                    continue
                declared = called
                default = arguments
            else:
                try:
                    # Element by element when a container was annotated: a list
                    # of constructed values is not a literal, and taking the
                    # whole thing or nothing would drop the member.
                    default = (_container_value(value) if container
                               else ast.literal_eval(value))
                except Exception:
                    continue
            for name in targets:
                # A leading underscore is Python for "mine", and it is how a
                # script keeps state the panel has no business showing. Saying
                # export() outright beats it: a member the author asked for by
                # name is not one to skip because of how it is spelled.
                if name.startswith("_") and not explicit:
                    continue
                described = {"name": name, "default": default,
                             "type": declared or "", "meta": meta}
                if container:
                    described["type"] = container[0]
                    described["elementType"] = container[1] or ""
                    if container[2]:
                        described["keyType"] = container[2]
                properties.append(described)

        classes.append({
            "name": node.name,
            "description": ast.get_docstring(node) or "",
            "bases": bases,
            "properties": properties,
            "methods": methods,
            "signals": signals,
            "ports": ports,
        })
    return {
        "classes": classes,
        "enums": [{"name": name, "values": values}
                  for name, values in enums.items()],
    }
)PY",
           globals);
  describe = globals["phantom_describe_script"];
  return describe;
}

// The type an annotation names, for a parameter, a return or a signal. An enum
// is said beside the number it is held as, whether the file's own or the
// engine's; so is a name nothing is registered under, which another script may
// be about to declare.
PhTypeInfo *annotatedType(const std::string &annotated,
                          const std::set<std::string> &enums,
                          std::string &typeName) {
  if (annotated == "bool")
    return PhTypeRegistry::getType<bool>();
  if (annotated == "int")
    return PhTypeRegistry::getType<int64_t>();
  if (annotated == "float")
    return PhTypeRegistry::getType<double>();
  if (annotated == "str")
    return PhTypeRegistry::getType<std::string>();
  if (annotated == "list")
    return PhTypeRegistry::getType<std::vector<PhVariant>>();
  if (annotated == "dict")
    return PhTypeRegistry::getType<std::map<std::string, PhVariant>>();
  if (enums.contains(annotated)) {
    typeName = annotated;
    return PhTypeRegistry::getType<int64_t>();
  }
  PhTypeInfo *type = PhTypeRegistry::findType(engineNameOf(annotated));
  if (type && type->isEnum()) {
    typeName = type->name();
    return PhTypeRegistry::getType<int64_t>();
  }
  if (!type)
    typeName = engineNameOf(annotated);
  return type;
}

PhScriptMethod readMethod(const py::dict &member,
                          const std::set<std::string> &enums) {
  PhScriptMethod method;
  method.name = member["name"].cast<std::string>();
  method.description = member["description"].cast<std::string>();

  const std::string returned =
      member["returns"].cast<py::dict>()["type"].cast<std::string>();
  method.returnsNothing = returned == "None";
  if (!method.returnsNothing)
    method.returnType = annotatedType(returned, enums, method.returnTypeName);

  for (const auto &handle : member["parameters"]) {
    py::dict described =
        py::reinterpret_borrow<py::object>(handle).cast<py::dict>();
    const std::string annotated = described["type"].cast<std::string>();
    PhScriptParameter &parameter = method.parameters.emplace_back();
    parameter.name = described["name"].cast<std::string>();
    parameter.type = annotatedType(annotated, enums, parameter.typeName);
    parameter.elementType = elementTypeName(described);
    if (!described.contains("default"))
      continue;

    py::object value = described["default"];
    if (value.is_none()) {
      parameter.defaultValue = PhVariant();
    } else if (annotated == "list" || annotated == "dict") {
      parameter.defaultValue =
          containerOfLiteral(value, annotated == "dict", parameter.elementType);
    } else if (typeOfDefault(value)) {
      parameter.defaultValue = PhPythonBindings::toPhVariant(value);
    } else {
      PhTypeInfo *built = nullptr;
      PhVariant made = valueOfDeclaredType(annotated, value, built);
      if (built)
        parameter.defaultValue = std::move(made);
    }
  }
  return method;
}

// An enum member, which the engine holds as the number behind it. Asked of a
// live object rather than derived from the description: the description says
// which enum a member belongs to, but converting is about the value in hand.
//
// Imported per call rather than cached: a static py::object outlives the
// interpreter and decrefs a dead object as the process unwinds. sys.modules
// already holds enum, so this is a dictionary lookup.
bool isEnumMember(const py::object &value) {
  if (value.is_none())
    return false;
  return py::isinstance(value, py::module_::import("enum").attr("Enum"));
}

// Give a member the value the engine holds for it, in the form the script
// declared it in. An enum is stored as a number; what is already there -- the
// class attribute, or what this member was last given -- says which enum to
// build it back into, so nothing has to be carried alongside the value.
void assignMember(const py::object &self, const std::string &name,
                  py::object value) {
  py::object held = py::getattr(self, name.c_str(), py::none());
  if (isEnumMember(held) && !isEnumMember(value))
    value = held.attr("__class__")(value);
  self.attr(name.c_str()) = std::move(value);
}

// Instance backed by a live Python object. Exported members are ordinary
// attributes, so reading one is an attribute lookup and nothing more.
// The attribute a script actually declared, for a name the engine asked for.
//
// The engine names its members in camelCase and each language spells them its
// own way, so a hook it calls `onUpdate` is `on_update` in a Python file. The
// engine's own spelling is tried first: a script is free to use it, and the
// hooks predating this convention are already snake either way.
//
// Empty when the script has neither, which is how an unimplemented hook is
// told apart from one that failed.
std::string pythonMemberName(const py::object &self, std::string_view name) {
  const std::string asked(name);
  if (py::hasattr(self, asked.c_str()))
    return asked;
  const std::string spelled = PhScriptNaming::snakeCase(asked);
  if (spelled != asked && py::hasattr(self, spelled.c_str()))
    return spelled;
  return {};
}

class PhPythonInstance : public PhScriptInstance {
public:
  // The enum each parameter takes a member of, or nothing, by method.
  using MethodEnums = std::map<std::string, std::vector<py::object>>;

  // `host` carries the instance, and outlives it.
  PhPythonInstance(py::object self, const PhObject *host,
                   std::vector<std::string> exported, MethodEnums enums)
      : _self(std::move(self)), _host(host), _exported(std::move(exported)),
        _enums(std::move(enums)) {}

  ~PhPythonInstance() override {
    py::gil_scoped_acquire gil;
    _enums.clear();
    _self = py::object();
  }

  const py::object &self() const { return _self; }

  bool hasMember(std::string_view name) const override {
    py::gil_scoped_acquire gil;
    return !pythonMemberName(_self, name).empty();
  }

  PhVariant get(std::string_view name) const override {
    py::gil_scoped_acquire gil;
    const std::string key = pythonMemberName(_self, name);
    if (key.empty())
      return {};
    try {
      py::object held = _self.attr(key.c_str());
      return valueFrom(held);
    } catch (const std::exception &e) {
      logScriptError(e,
                     std::format("Script get '{}' failed: {}", key, e.what()));
      return {};
    }
  }

  bool set(std::string_view name, const PhVariant &value) override {
    py::gil_scoped_acquire gil;
    try {
      // A member the script has not declared yet is created under the spelling
      // its own language uses.
      std::string key = pythonMemberName(_self, name);
      if (key.empty())
        key = PhScriptNaming::snakeCase(name);
      assignMember(_self, key, PhPythonBindings::toPyObject(value, _host));
      return true;
    } catch (const std::exception &e) {
      logScriptError(e,
                     std::format("Script set '{}' failed: {}", name, e.what()));
      return false;
    }
  }

  PhVariant call(std::string_view name,
                 std::span<const PhVariant> args) override {
    py::gil_scoped_acquire gil;
    const std::string key = pythonMemberName(_self, name);
    if (key.empty())
      return {};
    try {
      py::tuple arguments(args.size());
      const auto enums = _enums.find(key);
      for (size_t i = 0; i < args.size(); ++i) {
        py::object argument = PhPythonBindings::toPyObject(args[i], _host);
        if (enums != _enums.end() && i < enums->second.size() &&
            enums->second[i] && py::isinstance<py::int_>(argument))
          argument = enums->second[i](argument);
        arguments[i] = std::move(argument);
      }
      PhVariant result = valueFrom(_self.attr(key.c_str())(*arguments));
      // The script has finished speaking: an unfinished line is shown now
      // rather than waiting for a newline the next call might never write.
      PhPythonBindings::flushOutput();
      return result;
    } catch (const std::exception &e) {
      // A throwing hook must not take the frame down with it.
      PhPythonBindings::flushOutput();
      logScriptError(e,
                     std::format("Script call '{}' failed: {}", key, e.what()));
      return {};
    }
  }

  std::vector<StateEntry> captureState() const override {
    std::vector<StateEntry> state;
    state.reserve(_exported.size());
    for (const std::string &name : _exported)
      state.emplace_back(name, get(name));
    return state;
  }

  void restoreState(std::span<const StateEntry> state) override {
    for (const auto &[name, value] : state)
      set(name, value);
  }

private:
  // What the engine holds for an enum is the number behind the member.
  static PhVariant valueFrom(const py::object &held) {
    return PhPythonBindings::toPhVariant(
        isEnumMember(held) ? py::object(held.attr("value")) : held);
  }

  py::object _self;
  const PhObject *_host = nullptr;
  std::vector<std::string> _exported;
  MethodEnums _enums;
};

// Where the script sees an enum it names: its own, or the engine's by the name
// it imported. Null when it names none.
py::object enumNamed(const std::string &name, const py::dict &globals) {
  if (name.empty())
    return {};
  for (const std::string &spelled : {name, "Ph" + name})
    if (globals.contains(py::str(spelled)))
      if (py::object held = globals[py::str(spelled)];
          py::isinstance(held, py::module_::import("enum").attr("EnumType")))
        return held;
  return {};
}

PhPythonInstance::MethodEnums methodEnums(const PhScriptClass &cls,
                                          const py::dict &globals) {
  PhPythonInstance::MethodEnums found;
  for (const PhScriptMethod &method : cls.methods) {
    std::vector<py::object> enums;
    for (const PhScriptParameter &parameter : method.parameters)
      enums.push_back(enumNamed(parameter.typeName, globals));
    if (std::ranges::any_of(enums, [](const py::object &e) { return !!e; }))
      found.emplace(method.name, std::move(enums));
  }
  return found;
}

struct Module {
  // Kept so the module can be executed later: describing it does not run it,
  // and by the time something needs it to run the caller only has an id.
  PhScriptModuleSource source;
  py::object globals; // null until executed
  std::vector<PhScriptClass> classes;
  bool executed = false;
};

} // namespace

py::object phPythonScriptObject(const PhScriptInstance *instance) {
  const auto *python = dynamic_cast<const PhPythonInstance *>(instance);
  return python ? python->self() : py::object();
}

// Hidden, as pybind11 makes its own types: GCC warns of a type with default
// visibility holding a field of hidden type (-Wattributes).
#if defined(__GNUC__)
struct __attribute__((visibility("hidden"))) PhPythonDomain::Impl {
#else
struct PhPythonDomain::Impl {
#endif
  std::map<std::string, Module> modules;
  // className -> the Python class object, for instantiate().
  std::map<std::string, py::object> classes;
  // moduleId -> the name it is importable as, so unloading can retract it.
  std::map<std::string, std::string> moduleImportNames;
  bool finderInstalled = false;
  std::string name = "python";
};

PhPythonDomain::PhPythonDomain() : _impl(std::make_unique<Impl>()) {}

PhPythonDomain::~PhPythonDomain() {
  py::gil_scoped_acquire gil;
  _impl->classes.clear();
  _impl->modules.clear();
}

const std::string &PhPythonDomain::languageName() const { return _impl->name; }

// Import name for a module, derived from where its asset lives: the folder
// tree the user sees is the package path they type.
static std::string importNameFor(const PhScriptModuleSource &source) {
  if (source.path.empty())
    return {};
  std::filesystem::path path(source.path);
  std::string name = path.stem().string();
  return name;
}

// Turn the parsed shapes into what the engine understands. The base a script
// really extends may be reached through another class in the same file, so the
// chain is followed here rather than demanding the user name an engine base
// directly on every class.
std::vector<PhScriptClass>
PhPythonDomain::describeSource(const PhScriptModuleSource &source,
                               std::vector<PhScriptEnum> &enums) {
  py::dict described =
      describerFunction()(py::str(source.code)).cast<py::dict>();

  // Read before the classes: a member annotated with one of these is stored as
  // a number, and only the enum says which one it belongs to.
  std::set<std::string> enumNames;
  for (const auto &entryHandle : described["enums"]) {
    py::dict entry =
        py::reinterpret_borrow<py::object>(entryHandle).cast<py::dict>();
    PhScriptEnum declared;
    declared.name = entry["name"].cast<std::string>();
    declared.moduleId = source.id;
    for (const auto &valueHandle : entry["values"]) {
      py::dict value =
          py::reinterpret_borrow<py::object>(valueHandle).cast<py::dict>();
      declared.values.emplace_back(value["name"].cast<std::string>(),
                                   value["value"].cast<int64_t>());
    }
    enumNames.insert(declared.name);
    enums.push_back(std::move(declared));
  }

  struct Parsed {
    std::vector<std::string> bases;
    PhScriptClass cls;
  };
  std::vector<Parsed> parsed;

  for (const auto &entryHandle : described["classes"]) {
    py::dict entry =
        py::reinterpret_borrow<py::object>(entryHandle).cast<py::dict>();
    Parsed item;
    item.cls.name = entry["name"].cast<std::string>();
    item.cls.description = entry["description"].cast<std::string>();
    item.cls.moduleId = source.id;

    for (const auto &baseHandle : entry["bases"])
      item.bases.push_back(py::str(baseHandle).cast<std::string>());

    for (const auto &propertyHandle : entry["properties"]) {
      py::dict member =
          py::reinterpret_borrow<py::object>(propertyHandle).cast<py::dict>();
      py::object value = member["default"];
      const std::string declaredType = member.contains("type")
                                           ? member["type"].cast<std::string>()
                                           : std::string();
      PhTypeInfo *type = typeOfDefault(value);
      PhVariant defaultValue =
          type ? PhPythonBindings::toPhVariant(value) : PhVariant();

      std::vector<std::pair<std::string, PhVariant>> declaredMetadata;

      // list[float] / dict[str, PhVector2f]. One engine type serves every
      // element type -- there is no vector<T> to instantiate from a name learnt
      // at runtime -- so what it holds travels beside it, exactly as it does
      // from C#. Which is also why the annotation is the only thing that can
      // say what a container holds: [] is [], and [1.0] could be anything.
      const bool isMap = declaredType == "dict";
      std::string typeName;
      if (enumNames.contains(declaredType)) {
        // The value is the number the member stands for.
        typeName = declaredType;
      } else if (declaredType == "list" || isMap) {
        type = isMap
                   ? PhTypeRegistry::getType<std::map<std::string, PhVariant>>()
                   : PhTypeRegistry::getType<std::vector<PhVariant>>();
        const std::string element = elementTypeName(member);
        defaultValue = containerOfLiteral(value, isMap, element);
        declaredMetadata.emplace_back("elementType", PhVariant(element));
        if (member.contains("keyType"))
          declaredMetadata.emplace_back(
              "keyType", PhVariant(engineTypeNameOf(
                             member["keyType"].cast<std::string>())));
      } else if (!type && !declaredType.empty()) {
        // Not a scalar, so the annotation is the only thing that can say what
        // this is. A member whose type nothing names is left as script state.
        if (value.is_none()) {
          // obj: PhObject = None -- a reference, empty for now. There is
          // nothing to build: what the member holds is whatever the editor
          // points it at, and until then the honest value is no value.
          type = PhTypeRegistry::findType(engineNameOf(declaredType));
          if (!type)
            typeName = engineNameOf(declaredType);
        } else
          defaultValue = valueOfDeclaredType(declaredType, value, type);
      }
      if (!type && typeName.empty())
        continue; // not a kind the editor can show; plain script state
      PhScriptProperty property;
      property.name = member["name"].cast<std::string>();
      property.type = type;
      property.typeName = std::move(typeName);
      property.defaultValue = std::move(defaultValue);
      property.metadata = std::move(declaredMetadata);
      if (member.contains("meta"))
        for (const auto &[keyHandle, metaHandle] :
             member["meta"].cast<py::dict>())
          property.metadata.emplace_back(
              py::str(keyHandle).cast<std::string>(),
              PhPythonBindings::toPhVariant(
                  py::reinterpret_borrow<py::object>(metaHandle)));
      item.cls.properties.push_back(std::move(property));
    }

    for (const auto &methodHandle : entry["methods"])
      item.cls.methods.push_back(readMethod(
          py::reinterpret_borrow<py::object>(methodHandle).cast<py::dict>(),
          enumNames));

    for (const auto &signalHandle : entry["signals"]) {
      py::dict member =
          py::reinterpret_borrow<py::object>(signalHandle).cast<py::dict>();
      PhScriptSignal signal;
      signal.name = member["name"].cast<std::string>();
      signal.description = member["description"].cast<std::string>();
      const std::string event = member["type"].cast<std::string>();
      signal.carriesNothing = event == "void";
      if (!event.empty() && !signal.carriesNothing)
        signal.type = annotatedType(event, enumNames, signal.typeName);
      item.cls.declaredSignals.push_back(std::move(signal));
    }

    // Pins. Unlike a property, a port keeps its place even when nothing names
    // its type: an annotation the engine has no type for still connects, as
    // "any", and dropping it would lose the wire the graph was drawn with.
    for (const auto &portHandle : entry["ports"]) {
      py::dict member =
          py::reinterpret_borrow<py::object>(portHandle).cast<py::dict>();
      PhScriptPort port;
      port.name = member["name"].cast<std::string>();
      port.output = member["output"].cast<bool>();
      port.dataType = member["dataType"].cast<std::string>();

      const std::string declaredType = member["type"].cast<std::string>();
      port.exec = engineNameOf(declaredType) == "Exec";
      if (!port.exec) {
        port.type = PhTypeRegistry::findType(engineTypeNameOf(declaredType));
        py::object value = member["default"];
        if (!value.is_none()) {
          if (!port.type)
            port.type = typeOfDefault(value);
          port.defaultValue = PhPythonBindings::toPhVariant(value);
        }
      }
      item.cls.ports.push_back(std::move(port));
    }
    parsed.push_back(std::move(item));
  }

  const std::vector<std::string> &allowed = PhScriptType::allowedBaseTypes();
  // Read from the source text rather than from a class object, so the name is
  // as the script wrote it: PhComponent3d, which is Component3d to the engine.
  auto isEngineBase = [&allowed](const std::string &name) {
    return std::ranges::find(allowed, engineNameOf(name)) != allowed.end();
  };

  // A class extending a sibling gets that sibling's base, following as far as
  // the file goes. A cycle simply runs out of steps rather than hanging.
  auto engineBaseOf = [&](const std::string &className) -> std::string {
    std::string current = className;
    for (size_t step = 0; step < parsed.size() + 1; ++step) {
      const auto it = std::ranges::find_if(parsed, [&current](const Parsed &p) {
        return p.cls.name == current;
      });
      if (it == parsed.end())
        return {};
      for (const std::string &base : it->bases)
        if (isEngineBase(base))
          return engineNameOf(base); // what the engine registers it under
      if (it->bases.empty())
        return {};
      current = it->bases.front();
    }
    return {};
  };

  std::vector<PhScriptClass> classes;
  for (Parsed &item : parsed) {
    item.cls.baseTypeName = engineBaseOf(item.cls.name);
    if (item.cls.baseTypeName.empty())
      continue; // not something the engine can host
    classes.push_back(std::move(item.cls));
  }
  return classes;
}

PhScriptModuleResult
PhPythonDomain::loadModule(const PhScriptModuleSource &source) {
  py::gil_scoped_acquire gil;

  // Described, not run.
  //
  // Python has no way to hand back a class object without executing the module
  // that defines it, so the shape of a script is read out of its syntax tree
  // instead. That is what lets the editor list a script's classes, show their
  // exported properties and save them without the script ever running: a script
  // runs when the user asks it to, or when the scene it is attached to does.
  std::vector<PhScriptClass> classes;
  std::vector<PhScriptEnum> enums;
  try {
    classes = describeSource(source, enums);
  } catch (const std::exception &e) {
    // The previously loaded module stays; a typo must not take a scene down.
    PhScriptModuleResult failed = PhScriptModuleResult::fail(e.what());
    if (const ScriptPlace place = scriptPlaceOf(e, runFileNameOf(source));
        !place.file.empty())
      failed.diagnostics.push_back({place.file, place.line, false, e.what()});
    return failed;
  }

  // Whatever ran before came from code that no longer exists.
  retractExecution(source.id);

  for (const PhScriptClass &cls : classesOf(source.id))
    _impl->classes.erase(cls.name);

  Module module;
  module.source = source;
  module.classes = classes;
  _impl->modules[source.id] = std::move(module);
  PhScriptModuleResult result = PhScriptModuleResult::ok(source.id, classes);
  result.enums = std::move(enums);
  return result;
}

// Run the module, for the first time or after an edit.
//
// Every caller of this is a place where running is the point: building an
// instance, or another script importing this one (which is itself already
// running). Nothing that merely inspects a script comes through here.
bool PhPythonDomain::ensureExecuted(const std::string &moduleId) {
  auto it = _impl->modules.find(moduleId);
  if (it == _impl->modules.end())
    return false;
  if (it->second.executed)
    return true;

  const PhScriptModuleSource &source = it->second.source;

  py::dict globals;
  globals["__name__"] = source.id;
  globals["__file__"] = source.path;
  globals["__builtins__"] = py::module_::import("builtins");

  // Published before executing, so a module that imports a sibling which
  // imports it back finds a partially built module instead of looping.
  const std::string importName = importNameFor(source);
  installFinder();
  py::object moduleObject;
  if (!importName.empty()) {
    moduleObject = py::module_::import("types").attr("ModuleType")(importName);
    moduleObject.attr("__dict__").attr("update")(globals);
    py::module_::import("sys").attr("modules")[py::str(importName)] =
        moduleObject;
  }

  try {
    // Compiled under its own file name rather than exec'd as a string, so a
    // traceback names the script and the line.
    py::object builtins = py::module_::import("builtins");
    const std::string fileName = runFileNameOf(source);
    scriptRunFiles().insert(fileName);
    builtins.attr("exec")(builtins.attr("compile")(py::str(source.code),
                                                   py::str(fileName), "exec"),
                          globals);
  } catch (const std::exception &e) {
    if (!importName.empty())
      py::module_::import("sys").attr("modules").attr("pop")(
          py::str(importName), py::none());
    logScriptError(
        e,
        std::format("Script module {} failed to run: {}", moduleId, e.what()),
        runFileNameOf(source));
    return false;
  }

  // The executed namespace is what importers see.
  if (moduleObject)
    moduleObject.attr("__dict__").attr("update")(globals);

  // The classes were named by the description; here they become real objects.
  for (const PhScriptClass &cls : it->second.classes) {
    if (!globals.contains(py::str(cls.name)))
      continue;
    py::object value = globals[py::str(cls.name)];
    if (py::isinstance<py::type>(value))
      _impl->classes[cls.name] = value;
  }

  it->second.globals = globals;
  it->second.executed = true;
  if (!importName.empty())
    _impl->moduleImportNames[source.id] = importName;
  return true;
}

// Undo an execution, so the next one starts from the new code.
void PhPythonDomain::retractExecution(const std::string &moduleId) {
  auto it = _impl->modules.find(moduleId);
  if (it == _impl->modules.end() || !it->second.executed)
    return;

  if (auto name = _impl->moduleImportNames.find(moduleId);
      name != _impl->moduleImportNames.end()) {
    py::module_::import("sys").attr("modules").attr("pop")(
        py::str(name->second), py::none());
    _impl->moduleImportNames.erase(name);
  }
  it->second.globals = py::object();
  it->second.executed = false;
}

bool PhPythonDomain::unloadModule(const std::string &moduleId) {
  py::gil_scoped_acquire gil;
  auto it = _impl->modules.find(moduleId);
  if (it == _impl->modules.end())
    return false;
  for (const PhScriptClass &cls : it->second.classes)
    _impl->classes.erase(cls.name);
  retractExecution(moduleId);
  _impl->modules.erase(moduleId);
  return true;
}

// An import Python cannot satisfy is offered to the resolver, which reaches the
// project's script assets. That is what lets one script asset import another
// without either of them being on sys.path.
void PhPythonDomain::installFinder() {
  if (_impl->finderInstalled)
    return;
  _impl->finderInstalled = true;

  py::dict globals;
  globals["phantom_load_script_module"] =
      py::cpp_function([this](const std::string &name) -> py::object {
        auto source = resolveModule(name);
        if (!source)
          return py::none();
        // An import wants the module itself, so this one really does run it --
        // the script doing the importing is already running.
        const PhScriptModuleResult result = loadModule(*source);
        if (!result.success) {
          PH_LOG_ERROR("Script import '{}' failed: {}", name,
                       result.diagnostic);
          return py::none();
        }
        if (!ensureExecuted(result.moduleId))
          return py::none();
        return py::module_::import("sys").attr("modules").attr("get")(
            py::str(name), py::none());
      });

  py::exec(R"PY(
import sys
import importlib.util

class _PhantomScriptLoader:
    # The module is already built and registered by the time the loader runs;
    # importlib just needs to be handed it.
    def create_module(self, spec):
        return sys.modules.get(spec.name)

    def exec_module(self, module):
        pass

class _PhantomScriptFinder:
    def find_spec(self, name, path=None, target=None):
        if name in sys.modules:
            return None
        module = phantom_load_script_module(name)
        if module is None:
            return None
        return importlib.util.spec_from_loader(name, _PhantomScriptLoader())

if not any(type(f).__name__ == "_PhantomScriptFinder" for f in sys.meta_path):
    sys.meta_path.insert(0, _PhantomScriptFinder())
)PY",
           globals);
}

std::vector<std::string> PhPythonDomain::moduleIds() const {
  std::vector<std::string> ids;
  ids.reserve(_impl->modules.size());
  for (const auto &[id, module] : _impl->modules)
    ids.push_back(id);
  return ids;
}

std::vector<PhScriptClass>
PhPythonDomain::classesOf(const std::string &moduleId) const {
  auto it = _impl->modules.find(moduleId);
  return it == _impl->modules.end() ? std::vector<PhScriptClass>{}
                                    : it->second.classes;
}

std::unique_ptr<PhScriptInstance>
PhPythonDomain::instantiate(const std::string &className, PhObject *host) {
  if (!host)
    return nullptr;

  py::gil_scoped_acquire gil;

  const PhScriptClass *described = nullptr;
  for (const auto &[id, module] : _impl->modules)
    for (const PhScriptClass &cls : module.classes)
      if (cls.name == className)
        described = &cls;
  if (!described)
    return nullptr;

  // Building an object is the moment the script has to run, so this is where
  // its module is executed -- not when it was described.
  if (!ensureExecuted(described->moduleId))
    return nullptr;

  auto it = _impl->classes.find(className);
  if (it == _impl->classes.end())
    return nullptr;

  try {
    py::object cls = it->second;

    // Built without the generated __new__: that one would construct a second
    // C++ object, and this instance has to bind to the host that already
    // exists.
    py::object self = py::reinterpret_steal<py::object>(PyType_GenericNew(
        reinterpret_cast<PyTypeObject *>(cls.ptr()), nullptr, nullptr));
    self.attr("_cpp_ptr") = py::capsule(host, "cpp_ptr");
    // `self` can be kept by the script past its host (in a list, a global).
    PhPythonBindings::watch(self, host);
    // The host's own C++ type: attribute access for engine properties resolves
    // through it, while the script's own members stay plain Python attributes.
    self.attr("_cpp_type") = py::str(described->baseTypeName);

    // Exported members start at their declared defaults, per instance -- class
    // attributes would be shared by every object of the class.
    std::vector<std::string> exported;
    exported.reserve(described->properties.size());
    for (const PhScriptProperty &property : described->properties) {
      // Annotated with something the engine does not know: the script's own.
      if (!property.type && !PhTypeRegistry::findType(property.typeName))
        continue;
      assignMember(self, property.name,
                   PhPythonBindings::toPyObject(property.defaultValue));
      exported.push_back(property.name);
    }

    const py::dict &globals = _impl->modules.at(described->moduleId).globals;
    for (const PhScriptSignal &signal : described->declaredSignals)
      if (py::object carried = enumNamed(signal.typeName, globals))
        cls.attr(signal.name.c_str()).attr("_event") = carried;

    if (py::hasattr(self, "__init__"))
      self.attr("__init__")();

    return std::make_unique<PhPythonInstance>(std::move(self), host,
                                              std::move(exported),
                                              methodEnums(*described, globals));
  } catch (const std::exception &e) {
    logScriptError(e, std::format("Failed to instantiate script class {}: {}",
                                  className, e.what()));
    return nullptr;
  }
}

PhScriptResult PhPythonDomain::evaluate(const std::string &code,
                                        const PhScriptContext &context) {
  return PhPythonBindings::runStringWithContext(code, context);
}
