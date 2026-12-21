package phantom

import (
	"fmt"
	"math"
	"reflect"
	"sync"
)

const enginePackage = "phantom/engine"

var (
	objectType = reflect.TypeFor[Object]()
	errorType  = reflect.TypeFor[error]()
)

// Where the Object is inside a struct that embeds one, however deep. Nil for
// any other type.
func objectPath(t reflect.Type) []int {
	if t.Kind() != reflect.Struct {
		return nil
	}
	if found, ok := objectPaths.Load(t); ok {
		return found.([]int)
	}
	var path []int
	if t == objectType {
		path = []int{}
	} else {
		for i := range t.NumField() {
			field := t.Field(i)
			if !field.Anonymous {
				continue
			}
			if inner := objectPath(field.Type); inner != nil {
				path = append([]int{i}, inner...)
				break
			}
		}
	}
	objectPaths.Store(t, path)
	return path
}

var objectPaths sync.Map

// The engine's type a struct extends: the outermost of them it embeds.
func baseOf(t reflect.Type) string {
	if t.Kind() != reflect.Struct {
		return ""
	}
	if t.PkgPath() == enginePackage {
		return t.Name()
	}
	for i := range t.NumField() {
		if field := t.Field(i); field.Anonymous {
			if base := baseOf(field.Type); base != "" {
				return base
			}
		}
	}
	return ""
}

// The engine's name for a type, and for what a list or a map of it holds. Empty
// when it has none.
func engineType(t reflect.Type) (name, element string) {
	if enum := enumOf(t); enum != "" {
		return enum, ""
	}
	if t.PkgPath() == enginePackage {
		return t.Name(), ""
	}
	switch t.Kind() {
	case reflect.Bool:
		return "bool", ""
	case reflect.String:
		return "string", ""
	case reflect.Float32, reflect.Float64:
		return "double", ""
	case reflect.Int, reflect.Int8, reflect.Int16, reflect.Int32, reflect.Int64,
		reflect.Uint, reflect.Uint8, reflect.Uint16, reflect.Uint32, reflect.Uint64:
		return "int", ""
	case reflect.Slice:
		if element, _ = engineType(t.Elem()); element != "" || isAny(t.Elem()) {
			return "list", element
		}
	case reflect.Map:
		if t.Key().Kind() != reflect.String {
			break
		}
		if element, _ = engineType(t.Elem()); element != "" || isAny(t.Elem()) {
			return "dict", element
		}
	case reflect.Pointer:
		return classOf(t), ""
	case reflect.Struct:
		if t == objectType {
			return "Object", ""
		}
	}
	return "", ""
}

func isAny(t reflect.Type) bool {
	return t.Kind() == reflect.Interface && t.NumMethod() == 0
}

// A value as one of what crosses (toWire).
func plain(value any) any {
	if value == nil {
		return nil
	}
	return plainOf(reflect.ValueOf(value))
}

func plainOf(v reflect.Value) any {
	switch v.Kind() {
	case reflect.Bool:
		return v.Bool()
	case reflect.String:
		return v.String()
	case reflect.Float32, reflect.Float64:
		return v.Float()
	case reflect.Int, reflect.Int8, reflect.Int16, reflect.Int32, reflect.Int64:
		return v.Int()
	case reflect.Uint, reflect.Uint8, reflect.Uint16, reflect.Uint32, reflect.Uint64:
		return int64(v.Uint())
	case reflect.Pointer:
		if v.IsNil() {
			return nil
		}
		if classOf(v.Type()) != "" {
			return plainOf(v.Elem())
		}
	case reflect.Interface:
		if v.IsNil() {
			return nil
		}
		return plainOf(v.Elem())
	case reflect.Slice, reflect.Array:
		items := make([]any, v.Len())
		for i := range items {
			items[i] = plainOf(v.Index(i))
		}
		return items
	case reflect.Map:
		if v.Type().Key().Kind() != reflect.String {
			break
		}
		entries := make(map[string]any, v.Len())
		for each := v.MapRange(); each.Next(); {
			entries[each.Key().String()] = plainOf(each.Value())
		}
		return entries
	case reflect.Struct:
		if path := objectPath(v.Type()); path != nil {
			return v.FieldByIndex(path).Interface()
		}
		if v.Type() == nothingType {
			return nil
		}
	}
	panic(fmt.Sprintf("a %s is nothing the engine can take", v.Type()))
}

// As gives something of the engine's as a T, and whether it is one: a node that
// may be a camera, As[engine.Camera3d](node), or what Get and Call return,
// As[float64](o.Get("mass")).
func As[T any](value any) (T, bool) {
	out, ok := into(reflect.TypeFor[T](), plain(value))
	if !ok {
		var zero T
		return zero, false
	}
	return out.Interface().(T), true
}

// Numbers convert into each other, as they do for the engine's own members.
func into(t reflect.Type, value any) (reflect.Value, bool) {
	out := reflect.New(t).Elem()
	switch t.Kind() {
	case reflect.Interface:
		if !isAny(t) {
			return out, false
		}
		if value != nil {
			out.Set(reflect.ValueOf(value))
		}
		return out, true
	case reflect.Bool:
		switch v := value.(type) {
		case bool:
			out.SetBool(v)
			return out, true
		case int64:
			out.SetBool(v != 0)
			return out, true
		}
	case reflect.String:
		if v, ok := value.(string); ok {
			out.SetString(v)
			return out, true
		}
	case reflect.Float32, reflect.Float64:
		if v, ok := number(value); ok {
			out.SetFloat(v)
			return out, true
		}
	case reflect.Int, reflect.Int8, reflect.Int16, reflect.Int32, reflect.Int64:
		if v, ok := integer(value); ok {
			out.SetInt(v)
			return out, true
		}
	case reflect.Uint, reflect.Uint8, reflect.Uint16, reflect.Uint32, reflect.Uint64:
		if v, ok := integer(value); ok {
			out.SetUint(uint64(v))
			return out, true
		}
	case reflect.Slice:
		if value == nil {
			return out, true
		}
		items, ok := value.([]any)
		if !ok {
			return out, false
		}
		out.Set(reflect.MakeSlice(t, len(items), len(items)))
		for i, item := range items {
			each, ok := into(t.Elem(), item)
			if !ok {
				return out, false
			}
			out.Index(i).Set(each)
		}
		return out, true
	case reflect.Map:
		if value == nil {
			return out, true
		}
		entries, ok := value.(map[string]any)
		if !ok || t.Key().Kind() != reflect.String {
			return out, false
		}
		out.Set(reflect.MakeMapWithSize(t, len(entries)))
		for key, item := range entries {
			each, ok := into(t.Elem(), item)
			if !ok {
				return out, false
			}
			out.SetMapIndex(reflect.ValueOf(key).Convert(t.Key()), each)
		}
		return out, true
	case reflect.Pointer:
		// The script the object runs, which a script may only reach on the
		// thread they share: nil anywhere else, and while it is not running.
		if value == nil {
			return out, true
		}
		if v, ok := value.(Object); ok && classOf(t) != "" {
			if script := instanceOf(v.ref.script); script != nil && reflect.TypeOf(script.self) == t {
				out.Set(reflect.ValueOf(script.self))
			}
			return out, true
		}
	case reflect.Struct:
		if t == nothingType {
			return out, true
		}
		if value == nil {
			return out, objectPath(t) != nil
		}
		v, ok := value.(Object)
		if !ok || t != objectType && (t.PkgPath() != enginePackage || !v.is(t.Name())) {
			return out, false
		}
		out.FieldByIndex(objectPath(t)).Set(reflect.ValueOf(v))
		return out, true
	}
	return out, false
}

func number(value any) (float64, bool) {
	switch v := value.(type) {
	case float64:
		return v, true
	case int64:
		return float64(v), true
	case bool:
		if v {
			return 1, true
		}
		return 0, true
	}
	return 0, false
}

func integer(value any) (int64, bool) {
	switch v := value.(type) {
	case int64:
		return v, true
	case float64:
		// What Go makes of one that does not fit depends on the machine.
		return int64(max(math.MinInt64, min(math.MaxInt64-1024, v))), !math.IsNaN(v)
	case bool:
		if v {
			return 1, true
		}
		return 0, true
	}
	return 0, false
}
