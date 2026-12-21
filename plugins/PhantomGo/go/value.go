package phantom

// #include "abi.h"
import "C"

import (
	"fmt"
	"runtime"
	"unsafe"
)

// What crosses is one of nil, bool, int64, float64, string, Object, []any and
// map[string]any on this side, and a PhScriptValue on the engine's. Each side
// frees what it allocated.

func toWire(value any) (out C.PhScriptValue) {
	switch v := value.(type) {
	case nil:
	case bool:
		out._type = C.PH_VALUE_BOOL
		if v {
			out.integer = 1
		}
	case int64:
		out._type = C.PH_VALUE_INT
		out.integer = C.int64_t(v)
	case float64:
		out._type = C.PH_VALUE_DOUBLE
		out.number = C.double(v)
	case string:
		out._type = C.PH_VALUE_STRING
		out.text = C.CString(v)
	case Object:
		if v.ref == nil {
			return
		}
		// A handle of the value's own, given back when it is freed.
		out._type = C.PH_VALUE_OBJECT
		out.object = C.ph_host_retain(v.ref.pointer)
		out.owner = out.object
		out.typeName = C.CString(v.typeName)
		runtime.KeepAlive(v.ref)
	case []any:
		out._type = C.PH_VALUE_LIST
		out.items, out.count = blockOf(v)
	case map[string]any:
		out._type = C.PH_VALUE_MAP
		flat := make([]any, 0, 2*len(v))
		for key, each := range v {
			flat = append(flat, key, each)
		}
		out.items, out.count = blockOf(flat)
	default:
		return toWire(plain(value))
	}
	return
}

func blockOf(values []any) (*C.PhScriptValue, C.int32_t) {
	if len(values) == 0 {
		return nil, 0
	}
	items := (*C.PhScriptValue)(C.malloc(C.size_t(len(values)) * C.sizeof_PhScriptValue))
	for i, item := range values {
		unsafe.Slice(items, len(values))[i] = toWire(item)
	}
	return items, C.int32_t(len(values))
}

func freeWire(value C.PhScriptValue) {
	if value.owner != nil {
		C.ph_host_release(value.owner)
	}
	C.free(unsafe.Pointer(value.text))
	C.free(unsafe.Pointer(value.typeName))
	if value.items != nil {
		for _, item := range unsafe.Slice(value.items, int(value.count)) {
			freeWire(item)
		}
		C.free(unsafe.Pointer(value.items))
	}
}

// take: the handles in the value become this side's. Otherwise each object gets
// one of its own, and the engine keeps what it lent.
func fromWire(value *C.PhScriptValue, take bool) any {
	switch value._type {
	case C.PH_VALUE_BOOL:
		return value.integer != 0
	case C.PH_VALUE_INT:
		return int64(value.integer)
	case C.PH_VALUE_DOUBLE:
		return float64(value.number)
	case C.PH_VALUE_STRING:
		return C.GoString(value.text)
	case C.PH_VALUE_OBJECT:
		var held *ref
		if take && value.owner != nil {
			held = adopt(value.owner)
		} else {
			held = retain(value.object)
		}
		if held == nil {
			return nil
		}
		held.script = uint64(value.integer)
		return Object{ref: held, typeName: C.GoString(value.typeName)}
	case C.PH_VALUE_LIST:
		return listFromWire(value.items, value.count, take)
	case C.PH_VALUE_MAP:
		// Flat: key, value, key, value.
		flat := listFromWire(value.items, value.count, take)
		entries := make(map[string]any, len(flat)/2)
		for i := 0; i+1 < len(flat); i += 2 {
			entries[fmt.Sprint(flat[i])] = flat[i+1]
		}
		return entries
	}
	return nil
}

func listFromWire(items *C.PhScriptValue, count C.int32_t, take bool) []any {
	if items == nil || count <= 0 {
		return []any{}
	}
	wire := unsafe.Slice(items, int(count))
	values := make([]any, len(wire))
	for i := range wire {
		values[i] = fromWire(&wire[i], take)
	}
	return values
}

// Reads what the engine answered with and gives it back what it allocated.
func takeFromHost(value C.PhScriptValue) any {
	taken := fromWire(&value, true)
	freeFromHost(&value)
	return taken
}

func freeFromHost(value *C.PhScriptValue) {
	if value.text != nil {
		C.ph_host_free_string(value.text)
	}
	if value.typeName != nil {
		C.ph_host_free_string(value.typeName)
	}
	if value.items != nil {
		items := unsafe.Slice(value.items, int(value.count))
		for i := range items {
			freeFromHost(&items[i])
		}
		C.ph_host_free_list(value.items)
	}
}
