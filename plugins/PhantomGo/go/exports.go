package phantom

// #include "abi.h"
import "C"

import "unsafe"

// The functions the engine resolves. A panic must not leave one: it would end
// the process. What comes back instead is what a missing member gives.

//export ph_abi_version
func ph_abi_version() C.uint32_t { return C.PH_ABI_VERSION }

//export ph_install_host
func ph_install_host(api *C.PhScriptHostApi) {
	C.ph_host = *api
	redirectOutput()
}

//export ph_describe
func ph_describe() (text *C.char) {
	defer report()
	return C.CString(describe())
}

//export ph_free_string
func ph_free_string(text *C.char) { C.free(unsafe.Pointer(text)) }

//export ph_create
func ph_create(className *C.char, host unsafe.Pointer) (handle C.uint64_t) {
	defer report()
	return C.uint64_t(create(C.GoString(className), host))
}

//export ph_destroy
func ph_destroy(handle C.uint64_t) {
	defer report()
	destroy(uint64(handle))
}

//export ph_has
func ph_has(handle C.uint64_t, name *C.char) (has C.int32_t) {
	defer report()
	if each := instanceOf(uint64(handle)); each != nil && each.has(C.GoString(name)) {
		return 1
	}
	return 0
}

//export ph_get
func ph_get(handle C.uint64_t, name *C.char) (value C.PhScriptValue) {
	defer report()
	if each := instanceOf(uint64(handle)); each != nil {
		return toWire(each.get(C.GoString(name)))
	}
	return
}

//export ph_set
func ph_set(handle C.uint64_t, name *C.char, value C.PhScriptValue) (set C.int32_t) {
	defer report()
	if each := instanceOf(uint64(handle)); each != nil && each.set(C.GoString(name), fromWire(&value, false)) {
		return 1
	}
	return 0
}

//export ph_call
func ph_call(handle C.uint64_t, name *C.char, args *C.PhScriptValue, count C.int32_t) (answer C.PhScriptValue) {
	defer report()
	if each := instanceOf(uint64(handle)); each != nil {
		return toWire(each.call(C.GoString(name), listFromWire(args, count, false)))
	}
	return
}

//export ph_free_value
func ph_free_value(value C.PhScriptValue) { freeWire(value) }
