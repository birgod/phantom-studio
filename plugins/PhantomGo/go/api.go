package phantom

// What phantom/engine is written with.

// Which type each of the engine's embeds. Object's own say "Object", and a
// value's root nothing.
var lineage = map[string]string{}

// Lineage is called by generated code.
func Lineage(bases map[string]string) { lineage = bases }

// Whether an object is of a type, as far as what it was handed over as goes,
// and else as the engine says: a Node that is a Camera3d.
func (o Object) is(typeName string) bool {
	last := o.typeName
	for at, known := o.typeName, true; known && at != ""; at, known = lineage[at] {
		if at == typeName {
			return true
		}
		last = at
	}
	// A value is what it says.
	if base, value := lineage[last]; value && base == "" {
		return false
	}
	return Bool(o.Call("isInstanceOf", typeName))
}

// To is As where what the value is was declared.
func To[T any](value any) T {
	out, _ := As[T](value)
	return out
}

func Bool(value any) bool {
	out, _ := number(value)
	return out != 0
}

func Int(value any) int {
	out, _ := integer(value)
	return int(out)
}

func Float(value any) float64 {
	out, _ := number(value)
	return out
}

func Text(value any) string {
	out, _ := value.(string)
	return out
}

func AsObject(value any) Object {
	out, _ := value.(Object)
	return out
}

// Make is Create, of a type that is known to be there.
func Make(typeName string, args ...any) Object { return AsObject(Create(typeName, args...)) }
