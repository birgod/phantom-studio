package phantom

import (
	"encoding/json"
	"fmt"
	"math"
	"reflect"
	"slices"
	"strconv"
	"strings"
	"sync"
	"unicode"
	"unsafe"
)

// Exec is what an exec pin of a graph node is declared as: it says when to run,
// not what on.
//
//	Go   phantom.Exec `ph:"input"`
//	Done phantom.Exec `ph:"output"`
//
// s.Trigger("done") runs what follows.
type Exec struct{}

// Class is what Go cannot say of a struct while it runs. Written by generated
// code, as everything exported in this file is.
type Class struct {
	Name, Doc string
	Place     Place
	Fields    []Field // the tagged ones
	Methods   []Method
}

type Field struct {
	Name, Doc string
	Place     Place
}

// Place is where something is written; a file from the project's folder.
type Place struct {
	File string
	Line int
}

type Method struct {
	Name, Doc  string
	Parameters []string
	Place      Place
	Function   any // the method expression: (*Spinner).OnUpdate
}

type Enum struct {
	Name   string
	Type   reflect.Type
	Values []EnumValue
}

type EnumValue struct {
	Name  string `json:"name"`
	Value int64  `json:"value"`
}

type class struct {
	Class
	base       string
	structure  reflect.Type
	object     []int // where its engine object is (objectPath)
	make       func() any
	properties []*property // exported ones
	ports      []*property
	signals    []*signal
	methods    []*method
	members    map[string]any // *property or *method, by the engine's name
}

type property struct {
	name, doc          string
	typeName, elements string
	index              []int
	meta               map[string]any
	output, exec       bool   // of a port
	dataType           string // the graph's word for it, when it is given
}

type signal struct {
	name, doc string
	index     []int
	carries   reflect.Type
}

type method struct {
	*Method
	name     string
	function reflect.Value
	takes    []reflect.Type
	variadic bool
	returns  reflect.Type // nil for none
	fails    bool         // returns an error last
	// The call without reflection, for what a hook is called every frame with.
	direct func(self any, args []any)
}

var (
	registered []func() *class
	declared   = map[reflect.Type]string{} // a class's name, by *T
	enums      []Enum
	bases      = map[string]bool{}

	prepare sync.Once
	classes []*class
)

// ScriptBases says which of the engine's types scripts extend.
func ScriptBases(names ...string) {
	for _, name := range names {
		bases[name] = true
	}
}

func RegisterEnum[T any](name string, values ...EnumValue) {
	enums = append(enums, Enum{name, reflect.TypeFor[T](), values})
}

func enumOf(t reflect.Type) string {
	for _, enum := range enums {
		if enum.Type == t {
			return enum.Name
		}
	}
	return ""
}

// The class a pointer is to, or "".
func classOf(t reflect.Type) string { return declared[t] }

// Register declares a class. create makes one as it starts; nil for zeroes.
func Register[T any](create func() *T, written Class) {
	declared[reflect.TypeFor[*T]()] = written.Name
	registered = append(registered, func() *class {
		structure := reflect.TypeFor[T]()
		made := &class{
			Class:     written,
			base:      baseOf(structure),
			structure: structure,
			object:    objectPath(structure),
			members:   map[string]any{},
			make: func() any {
				if create != nil {
					if each := create(); each != nil {
						return each
					}
				}
				return new(T)
			},
		}
		// Embedding a type nothing extends -- a vector -- is only Go.
		if !bases[made.base] {
			return nil
		}
		for i := range written.Fields {
			made.addField(&written.Fields[i])
		}
		for i := range written.Methods {
			each := made.addMethod(&written.Methods[i])
			switch function := each.Function.(type) {
			case func(*T):
				each.direct = func(self any, _ []any) { function(self.(*T)) }
			case func(*T, float64):
				each.direct = func(self any, args []any) {
					var value float64
					if len(args) > 0 {
						value, _ = number(args[0])
					}
					function(self.(*T), value)
				}
			}
		}
		return made
	})
}

// The engine's spelling of a Go name: OnUpdate is onUpdate, URLPath urlPath.
func engineName(name string) string {
	runes := []rune(name)
	for i, r := range runes {
		if !unicode.IsUpper(r) || i > 0 && i+1 < len(runes) && unicode.IsLower(runes[i+1]) {
			break
		}
		runes[i] = unicode.ToLower(r)
	}
	return string(runes)
}

func (c *class) complain(at Place, format string, args ...any) {
	logAt(levelError, at.File, at.Line, c.Name+": "+fmt.Sprintf(format, args...))
}

func (c *class) addField(declared *Field) {
	field, found := c.structure.FieldByName(declared.Name)
	if !found {
		return
	}
	if reflect.PointerTo(field.Type).Implements(declaredSignalType) {
		made := reflect.New(field.Type).Interface().(declaredSignal)
		c.signals = append(c.signals, &signal{engineName(field.Name), declared.Doc, field.Index, made.carries()})
		return
	}
	words := splitTag(field.Tag.Get("ph"))
	each := &property{
		name:   engineName(field.Name),
		doc:    declared.Doc,
		index:  field.Index,
		meta:   map[string]any{},
		output: words[0] == "output",
		exec:   field.Type == reflect.TypeFor[Exec](),
	}
	port := each.output || words[0] == "input"
	if !port && words[0] != "export" {
		c.complain(declared.Place, "%s is tagged %q, which is nothing here", field.Name, words[0])
		return
	}
	each.typeName, each.elements = engineType(field.Type)
	// A port takes what the engine has no type for: it goes from one script to
	// another.
	if each.typeName == "" && !port || each.exec && !port {
		c.complain(declared.Place, "%s cannot be exported: the engine has no type for %s", field.Name, field.Type)
		return
	}
	if each.elements != "" {
		each.meta["elementType"] = each.elements
	}
	for _, word := range words[1:] {
		key, value, given := strings.Cut(word, "=")
		switch {
		case port && key == "type":
			each.dataType = fmt.Sprint(tagValue(value))
		case given:
			each.meta[key] = tagValue(value)
		default:
			each.meta[key] = true
		}
	}
	if port {
		c.ports = append(c.ports, each)
	} else {
		c.properties = append(c.properties, each)
	}
	// An exec pin has no value to hand over.
	if !each.exec {
		c.members[each.name] = each
	}
}

// At the commas that are not between single quotes.
func splitTag(tag string) []string {
	words := []string{""}
	quoted := false
	for _, r := range tag {
		if r == '\'' {
			quoted = !quoted
		}
		if r == ',' && !quoted {
			words = append(words, "")
			continue
		}
		words[len(words)-1] += string(r)
	}
	for i := range words {
		words[i] = strings.TrimSpace(words[i])
	}
	return words
}

func tagValue(text string) any {
	text = strings.TrimSpace(text)
	if len(text) > 1 && text[0] == '\'' && text[len(text)-1] == '\'' {
		return text[1 : len(text)-1]
	}
	if number, err := strconv.ParseFloat(text, 64); err == nil {
		return number
	}
	if text == "true" || text == "false" {
		return text == "true"
	}
	return text
}

func (c *class) addMethod(declared *Method) *method {
	function := reflect.ValueOf(declared.Function)
	t := function.Type()
	each := &method{Method: declared, name: engineName(declared.Name), function: function, variadic: t.IsVariadic()}
	for i := 1; i < t.NumIn(); i++ {
		each.takes = append(each.takes, t.In(i))
	}
	results := t.NumOut()
	if results > 0 && t.Out(results-1) == errorType {
		each.fails = true
		results--
	}
	if results > 0 {
		each.returns = t.Out(0)
	}
	c.methods = append(c.methods, each)
	c.members[each.name] = each
	return each
}

func prepared() []*class {
	prepare.Do(func() {
		for _, declare := range registered {
			func() {
				defer report()
				made := declare()
				if made == nil {
					return
				}
				if i := slices.IndexFunc(classes, func(c *class) bool { return c.Name == made.Name }); i >= 0 {
					made.complain(made.Place, "%s has a class of that name already", classes[i].Place.File)
					return
				}
				classes = append(classes, made)
			}()
		}
	})
	return classes
}

func classNamed(name string) *class {
	for _, each := range prepared() {
		if each.Name == name {
			return each
		}
	}
	return nil
}

// --- What the engine is told ---------------------------------------------------

type described map[string]any

func describe() string {
	list := []described{}
	for _, each := range prepared() {
		func() {
			defer report()
			list = append(list, each.describe())
		}()
	}
	declared := []described{}
	for _, enum := range enums {
		declared = append(declared, described{"name": enum.Name, "values": enum.Values})
	}
	text, err := json.Marshal(described{"classes": list, "enums": declared})
	if err != nil {
		panic(err)
	}
	return string(text)
}

func (c *class) describe() described {
	start := reflect.ValueOf(c.make()).Elem()
	properties := []described{}
	for _, each := range c.properties {
		properties = append(properties, described{
			"name":        each.name,
			"type":        each.typeName,
			"description": each.doc,
			"default":     written(plainOf(start.FieldByIndex(each.index))),
			"meta":        each.meta,
		})
	}
	ports := []described{}
	for _, each := range c.ports {
		port := described{"name": each.name, "type": each.typeName, "output": each.output, "exec": each.exec, "dataType": each.dataType}
		if !each.exec && each.typeName != "" {
			port["default"] = written(plainOf(start.FieldByIndex(each.index)))
		}
		ports = append(ports, port)
	}
	signals := []described{}
	for _, each := range c.signals {
		carries := "void"
		if each.carries != nothingType {
			carries, _ = engineType(each.carries)
		}
		signals = append(signals, described{"name": each.name, "description": each.doc, "type": carries})
	}
	methods := []described{}
	for _, each := range c.methods {
		parameters := []described{}
		for i, takes := range each.takes {
			name, elements := engineType(takes)
			parameter := described{"type": name, "elementType": elements}
			if i < len(each.Parameters) {
				parameter["name"] = each.Parameters[i]
			}
			parameters = append(parameters, parameter)
		}
		returns := "void"
		if each.returns != nil {
			returns, _ = engineType(each.returns)
		}
		methods = append(methods, described{
			"name":        each.name,
			"description": each.Doc,
			"parameters":  parameters,
			"returns":     returns,
		})
	}
	return described{
		"name":         c.Name,
		"baseTypeName": c.base,
		"description":  c.Doc,
		"sourceFile":   c.Place.File,
		"properties":   properties,
		"ports":        ports,
		"signals":      signals,
		"methods":      methods,
	}
}

// A value as JSON has it. An object, and a number that is none, are null: the
// engine puts the type's own zero there.
func written(value any) any {
	switch v := value.(type) {
	case Object:
		return nil
	case float64:
		if math.IsNaN(v) || math.IsInf(v, 0) {
			return nil
		}
	case []any:
		for i := range v {
			v[i] = written(v[i])
		}
	case map[string]any:
		for key := range v {
			v[key] = written(v[key])
		}
	}
	return value
}

// --- The objects there are -------------------------------------------------------

type instance struct {
	class *class
	self  any // *T
	life  *life
}

var (
	instances     = map[uint64]*instance{}
	instancesLock sync.RWMutex
	lastHandle    uint64
)

func create(className string, host unsafe.Pointer) uint64 {
	kind := classNamed(className)
	if kind == nil {
		return 0
	}
	each := &instance{class: kind, self: kind.make(), life: &life{}}
	object := hostObject(host)
	object.life = each.life
	self := reflect.ValueOf(each.self).Elem()
	self.FieldByIndex(kind.object).Set(reflect.ValueOf(object))
	for _, signal := range kind.signals {
		self.FieldByIndex(signal.index).Addr().Interface().(declaredSignal).bind(object, signal.name)
	}

	instancesLock.Lock()
	defer instancesLock.Unlock()
	lastHandle++
	instances[lastHandle] = each
	return lastHandle
}

func destroy(handle uint64) {
	instancesLock.Lock()
	each := instances[handle]
	delete(instances, handle)
	instancesLock.Unlock()
	if each != nil {
		each.life.stop()
	}
}

func instanceOf(handle uint64) *instance {
	instancesLock.RLock()
	defer instancesLock.RUnlock()
	return instances[handle]
}

func (i *instance) has(name string) bool {
	// Every script starts and stops, whether or not it wants to hear: that is
	// how long its Context lasts.
	return i.class.members[name] != nil || name == "onStart" || name == "onStop"
}

func (i *instance) field(name string) (reflect.Value, bool) {
	if each, ok := i.class.members[name].(*property); ok {
		return reflect.ValueOf(i.self).Elem().FieldByIndex(each.index), true
	}
	return reflect.Value{}, false
}

func (i *instance) get(name string) any {
	if field, ok := i.field(name); ok {
		return plainOf(field)
	}
	return nil
}

func (i *instance) set(name string, value any) bool {
	field, ok := i.field(name)
	if !ok {
		return false
	}
	converted, ok := into(field.Type(), value)
	if ok {
		field.Set(converted)
	}
	return ok
}

func (i *instance) call(name string, args []any) any {
	switch name {
	case "onStart":
		i.life.start()
	case "onStop":
		defer i.life.stop()
	}
	each, ok := i.class.members[name].(*method)
	if !ok {
		return nil
	}
	if each.direct != nil {
		each.direct(i.self, args)
		return nil
	}
	return each.call(i, args)
}

func (m *method) call(on *instance, args []any) any {
	fixed := len(m.takes)
	if m.variadic {
		fixed--
	}
	in := make([]reflect.Value, 1, 1+max(fixed, len(args)))
	in[0] = reflect.ValueOf(on.self)
	for i := range max(fixed, len(args)) {
		var takes reflect.Type
		switch {
		case i < fixed:
			takes = m.takes[i]
		case m.variadic:
			takes = m.takes[fixed].Elem()
		default: // more than it takes
			continue
		}
		// One not given is a zero.
		value := reflect.Zero(takes)
		if i < len(args) {
			var ok bool
			if value, ok = into(takes, args[i]); !ok {
				on.class.complain(m.Place, "%s was called with a %T where it takes a %s", m.Name, args[i], takes)
				return nil
			}
		}
		in = append(in, value)
	}
	out := m.function.Call(in)
	if m.fails {
		if err := out[len(out)-1]; !err.IsNil() {
			on.class.complain(m.Place, "%s: %v", m.Name, err.Interface())
		}
	}
	if m.returns == nil {
		return nil
	}
	return plainOf(out[0])
}
