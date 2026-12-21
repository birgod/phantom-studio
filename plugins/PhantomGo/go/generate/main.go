// Command generate writes the Go a project's scripts are built with: what Go
// cannot say of a package while it runs (which structs it has, their methods'
// parameters, what the comments say), and the program that takes them all in.
//
// Run in the project's folder. Nothing is written among the scripts: the
// compiler is told of the files in overlay.json, as if they were there.
package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"go/ast"
	"go/build"
	"go/format"
	"go/parser"
	"go/scanner"
	"go/token"
	"hash/fnv"
	"maps"
	"os"
	"path"
	"path/filepath"
	"reflect"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"unicode/utf8"
)

const (
	module     = "project"
	runtime    = "phantom"
	engine     = "phantom/engine"
	assets     = "assets"
	staged     = ".phantom/go/src"      // scripts kept inside their assets
	output     = ".phantom/go/generate" // what this writes
	program    = "phantom_scripts"      // the folder that is not there
	classFile  = "zz_phantom_classes.go"
	notAScript = "a script is not a program: name its package after its folder"
)

// A folder of scripts: one Go package.
type folder struct {
	compiled string // where the compiler finds it
	name     string // its package clause
	files    []*file
	structs  map[string]*structure
	enums    []*enum
	makers   map[string]bool // New<struct>, as this declares it
}

type file struct {
	path     string // where it is
	compiled string // where the compiler finds it
	syntax   *ast.File
	imports  map[string]string // by the name the file gives them
	unnamed  []string          // those it gives none
}

type structure struct {
	name    string
	doc     string
	in      *file
	place   token.Pos
	exports bool
	fields  *ast.FieldList
	methods []*ast.FuncDecl
}

type enum struct {
	name   string
	values []string
}

var (
	files    = token.NewFileSet()
	packages = map[string]*folder{} // by where the compiler finds them
	failed   bool
)

func complain(place token.Pos, format string, args ...any) {
	complainAt(files.Position(place), fmt.Sprintf(format, args...))
}

// As the compiler does, so that both are read the same way.
func complainAt(place token.Position, message string) {
	fmt.Printf("%s:%d:%d: %s\n", place.Filename, place.Line, place.Column, message)
	failed = true
}

func main() {
	read()
	for _, each := range ordered() {
		each.declarations()
	}
	if failed {
		os.Exit(1)
	}
	if err := write(); err != nil {
		fmt.Println(err)
		os.Exit(1)
	}
	if failed {
		os.Exit(1)
	}
}

func ordered() []*folder {
	var list []*folder
	for _, key := range slices.Sorted(maps.Keys(packages)) {
		list = append(list, packages[key])
	}
	return list
}

// --- Reading ---------------------------------------------------------------------

func read() {
	filepath.WalkDir(assets, func(name string, entry os.DirEntry, err error) error {
		if err != nil {
			return nil
		}
		name = filepath.ToSlash(name)
		if entry.IsDir() {
			if strings.HasPrefix(entry.Name(), ".") {
				return filepath.SkipDir
			}
			return nil
		}
		if in := path.Dir(name); importable(in) {
			add(name, in)
		} else {
			add(name, program+"/"+identifier(in))
		}
		return nil
	})
	// Each on its own: what one asset holds knows nothing of another's.
	entries, _ := os.ReadDir(staged)
	for _, entry := range entries {
		if !entry.IsDir() {
			add(staged+"/"+entry.Name(), program+"/"+identifier(strings.TrimSuffix(entry.Name(), ".go")))
		}
	}
}

func add(name, in string) {
	if !strings.HasSuffix(name, ".go") {
		return
	}
	// The files Go itself would leave out: tests, and another system's.
	if match, err := build.Default.MatchFile(path.Dir(name), path.Base(name)); err == nil && !match ||
		strings.HasSuffix(name, "_test.go") {
		return
	}
	syntax, err := parser.ParseFile(files, name, nil, parser.ParseComments|parser.SkipObjectResolution)
	if err != nil {
		var list scanner.ErrorList
		if !errors.As(err, &list) {
			complainAt(token.Position{Filename: name, Line: 1}, err.Error())
			return
		}
		list.RemoveMultiples()
		for _, each := range list {
			complainAt(each.Pos, each.Msg)
		}
		return
	}

	to := packages[in]
	switch {
	case syntax.Name.Name == "main":
		complain(syntax.Name.Pos(), notAScript)
		return
	case to == nil:
		to = &folder{compiled: in, name: syntax.Name.Name, structs: map[string]*structure{}, makers: map[string]bool{}}
		packages[in] = to
	case to.name != syntax.Name.Name:
		complain(syntax.Name.Pos(), "package %s in a folder where %s is package %s: a folder is one package",
			syntax.Name.Name, path.Base(to.files[0].path), to.name)
		return
	}
	each := &file{path: name, compiled: in + "/" + path.Base(name), syntax: syntax, imports: map[string]string{}}
	for _, spec := range syntax.Imports {
		target, _ := strconv.Unquote(spec.Path.Value)
		if spec.Name == nil {
			each.unnamed = append(each.unnamed, target)
		} else {
			each.imports[spec.Name.Name] = target
		}
	}
	to.files = append(to.files, each)
}

// What a file means by the name of an import.
func (f *file) imported(name string) string {
	if target := f.imports[name]; target != "" {
		return target
	}
	for _, target := range f.unnamed {
		own := path.Base(target)
		if scripts := packages[strings.TrimPrefix(target, module+"/")]; scripts != nil {
			own = scripts.name
		}
		if own == name {
			return target
		}
	}
	return ""
}

var element = regexp.MustCompile(`^[A-Za-z0-9_+~-][A-Za-z0-9._+~-]*$`)

// Whether Go takes a folder's path in an import. It takes fewer than a person
// names folders with: no spaces, no letters beyond ASCII.
func importable(folder string) bool {
	for _, each := range strings.Split(folder, "/") {
		if !element.MatchString(each) || strings.HasSuffix(each, ".") {
			return false
		}
	}
	return true
}

// One name for each path, of a length any file system takes.
func identifier(text string) string {
	var out strings.Builder
	for _, r := range text {
		if r < utf8.RuneSelf && (r >= 'a' && r <= 'z' || r >= 'A' && r <= 'Z' || r >= '0' && r <= '9') {
			out.WriteRune(r)
		} else {
			out.WriteByte('_')
		}
	}
	sum := fnv.New64a()
	sum.Write([]byte(text))
	return fmt.Sprintf("%.60s_%x", out.String(), sum.Sum64())
}

func (f *folder) declarations() {
	types := map[string]bool{} // those an enum may be
	for _, each := range f.files {
		for _, declaration := range each.syntax.Decls {
			switch d := declaration.(type) {
			case *ast.GenDecl:
				if d.Tok == token.TYPE {
					f.types(each, d, types)
				}
			case *ast.FuncDecl:
				if d.Recv == nil && makes(d) != "" {
					f.makers[makes(d)] = true
				}
			}
		}
	}
	values := map[string][]string{}
	for _, each := range f.files {
		for _, declaration := range each.syntax.Decls {
			switch d := declaration.(type) {
			case *ast.GenDecl:
				if d.Tok == token.CONST {
					constants(d, types, values)
				}
			case *ast.FuncDecl:
				if d.Recv == nil || len(d.Recv.List) != 1 || !d.Name.IsExported() {
					continue
				}
				receiver := d.Recv.List[0].Type
				if pointer, ok := receiver.(*ast.StarExpr); ok {
					receiver = pointer.X
				}
				if name, ok := receiver.(*ast.Ident); ok && f.structs[name.Name] != nil {
					f.structs[name.Name].methods = append(f.structs[name.Name].methods, d)
				}
			}
		}
	}
	for _, name := range slices.Sorted(maps.Keys(values)) {
		f.enums = append(f.enums, &enum{name, values[name]})
	}
}

func (f *folder) types(in *file, d *ast.GenDecl, enums map[string]bool) {
	for _, spec := range d.Specs {
		t := spec.(*ast.TypeSpec)
		switch kind := t.Type.(type) {
		case *ast.StructType:
			doc := t.Doc
			if doc == nil && len(d.Specs) == 1 {
				doc = d.Doc
			}
			f.structs[t.Name.Name] = &structure{
				name:    t.Name.Name,
				doc:     strings.TrimSpace(doc.Text()),
				in:      in,
				place:   t.Name.Pos(),
				exports: t.Name.IsExported() && t.TypeParams == nil && !t.Assign.IsValid(),
				fields:  kind.Fields,
			}
		case *ast.Ident:
			if t.Name.IsExported() && !t.Assign.IsValid() && strings.HasPrefix(strings.TrimPrefix(kind.Name, "u"), "int") {
				enums[t.Name.Name] = true
			}
		}
	}
}

// The struct a function starts, when it is that struct's New.
func makes(d *ast.FuncDecl) string {
	name, ok := strings.CutPrefix(d.Name.Name, "New")
	if !ok || d.Type.TypeParams != nil || len(d.Type.Params.List) > 0 || d.Type.Results.NumFields() != 1 {
		return ""
	}
	if pointer, ok := d.Type.Results.List[0].Type.(*ast.StarExpr); ok {
		if made, ok := pointer.X.(*ast.Ident); ok && made.Name == name {
			return name
		}
	}
	return ""
}

// A constant with neither type nor value takes both from the one before it,
// which is how iota is written.
func constants(d *ast.GenDecl, types map[string]bool, values map[string][]string) {
	last := ""
	for _, spec := range d.Specs {
		v := spec.(*ast.ValueSpec)
		if v.Type != nil || len(v.Values) > 0 {
			last = ""
			if name, ok := v.Type.(*ast.Ident); ok && types[name.Name] {
				last = name.Name
			}
		}
		if last == "" {
			continue
		}
		for _, name := range v.Names {
			if name.IsExported() {
				values[last] = append(values[last], name.Name)
			}
		}
	}
}

// --- What a struct is ------------------------------------------------------------

// A struct's own members and those of what it embeds, nearest first.
type members struct {
	extends bool // something of the engine's, at some depth
	fields  []*ast.Field
	methods []*ast.FuncDecl
	seen    map[string]bool
}

func (f *folder) membersOf(s *structure) members {
	found := members{seen: map[string]bool{}}
	type step struct {
		folder *folder
		of     *structure
	}
	visited := map[*structure]bool{s: true}
	for level := []step{{f, s}}; len(level) > 0; {
		var next []step
		for _, at := range level {
			for _, method := range at.of.methods {
				if !found.seen[method.Name.Name] {
					found.seen[method.Name.Name] = true
					found.methods = append(found.methods, method)
				}
			}
			for _, field := range at.of.fields.List {
				if len(field.Names) > 0 {
					signal := at.of.in.isSignal(field.Type)
					if tagOf(field) == "" && !(signal && field.Names[0].IsExported()) {
						continue
					}
					if !field.Names[0].IsExported() {
						complain(field.Names[0].Pos(), "%s is tagged for the engine, which only sees a name that starts with a capital", field.Names[0].Name)
					}
					found.fields = append(found.fields, field)
					continue
				}
				folder, of, extends := at.folder.embedded(at.of.in, field.Type)
				found.extends = found.extends || extends
				if of != nil && !visited[of] {
					visited[of] = true
					next = append(next, step{folder, of})
				}
			}
		}
		level = next
	}
	return found
}

func (f *file) isSignal(t ast.Expr) bool {
	if carrying, ok := t.(*ast.IndexExpr); ok {
		t = carrying.X
	}
	switch t := t.(type) {
	case *ast.Ident:
		return t.Name == "Signal" && f.imports["."] == runtime
	case *ast.SelectorExpr:
		from, ok := t.X.(*ast.Ident)
		return ok && t.Sel.Name == "Signal" && f.imported(from.Name) == runtime
	}
	return false
}

func tagOf(field *ast.Field) string {
	if field.Tag == nil {
		return ""
	}
	text, _ := strconv.Unquote(field.Tag.Value)
	return reflect.StructTag(text).Get("ph")
}

// What an embedded field is: a struct of the project's scripts, or something of
// the engine's.
func (f *folder) embedded(in *file, t ast.Expr) (*folder, *structure, bool) {
	switch t := t.(type) {
	case *ast.StarExpr:
		if _, _, extends := f.embedded(in, t.X); extends {
			complain(t.Pos(), "embed the engine's type itself, not a pointer to it: a pointer starts as nil")
		}
	case *ast.Ident:
		if own := f.structs[t.Name]; own != nil {
			return f, own, false
		}
		return nil, nil, in.imports["."] == engine
	case *ast.SelectorExpr:
		from, ok := t.X.(*ast.Ident)
		if !ok {
			break
		}
		target := in.imported(from.Name)
		if target == engine {
			return nil, nil, true
		}
		if other := packages[strings.TrimPrefix(target, module+"/")]; other != nil {
			return other, other.structs[t.Sel.Name], false
		}
	}
	return nil, nil, false
}

// --- Writing -----------------------------------------------------------------------

func write() error {
	overlay := map[string]string{}
	renamed := map[string]string{} // compiled under another path than their own
	written := map[string]bool{}
	put := func(name, compiled string, text []byte) error {
		formatted, err := format.Source(text)
		if err != nil {
			return fmt.Errorf("%s: %w", name, err)
		}
		name = output + "/" + name
		written[name] = true
		overlay[compiled] = name
		return writeFile(name, formatted)
	}

	var imports bytes.Buffer
	for _, each := range ordered() {
		fmt.Fprintf(&imports, "\t_ %q\n", module+"/"+each.compiled)
		for _, file := range each.files {
			if file.compiled != file.path {
				overlay[file.compiled] = file.path
				renamed[file.compiled] = file.path
			}
		}
		if text := each.registration(); text != nil {
			if err := put(identifier(each.compiled)+".go", each.compiled+"/"+classFile, text); err != nil {
				return err
			}
		}
	}

	var text bytes.Buffer
	fmt.Fprintf(&text, "// Code generated by Phantom Studio. DO NOT EDIT.\n\npackage main\n\nimport (\n\t\"phantom\"\n\t_ %q\n%s)\n\n", engine, &imports)
	fmt.Fprintf(&text, "func init() {\n\tphantom.Sources(%#v)\n}\n\nfunc main() {}\n", renamed)
	if err := put("main.go", program+"/main.go", text.Bytes()); err != nil {
		return err
	}
	engine, sources, err := trimmed()
	if err != nil {
		return err
	}
	for _, source := range sources {
		overlay[source] = "" // not there
	}
	if err := put("engine.go", engineFolder+"/engine.go", engine); err != nil {
		return err
	}
	list, err := json.MarshalIndent(map[string]any{"Replace": overlay}, "", "  ")
	if err != nil {
		return err
	}
	if err := writeFile(output+"/overlay.json", list); err != nil {
		return err
	}
	written[output+"/overlay.json"] = true
	entries, _ := os.ReadDir(output)
	for _, entry := range entries {
		if name := output + "/" + entry.Name(); !written[name] {
			os.Remove(name)
		}
	}
	return nil
}

func writeFile(name string, text []byte) error {
	if before, err := os.ReadFile(name); err == nil && bytes.Equal(before, text) {
		return nil
	}
	if err := os.MkdirAll(path.Dir(name), 0o777); err != nil {
		return err
	}
	return os.WriteFile(name, text, 0o666)
}

// What a package's own init tells the runtime. Nil when it declares nothing the
// engine would know.
func (f *folder) registration() []byte {
	var body bytes.Buffer
	for _, each := range f.enums {
		fmt.Fprintf(&body, "\tphantom_runtime.RegisterEnum[%s](%q", each.name, each.name)
		for _, value := range each.values {
			// ModeIdle is Mode's Idle.
			name := value
			if short := strings.TrimPrefix(value, each.name); short != "" {
				name = short
			}
			fmt.Fprintf(&body, ", phantom_runtime.EnumValue{Name: %q, Value: int64(%s)}", name, value)
		}
		fmt.Fprintf(&body, ")\n")
	}
	for _, name := range slices.Sorted(maps.Keys(f.structs)) {
		s := f.structs[name]
		if !s.exports {
			continue
		}
		found := f.membersOf(s)
		if !found.extends {
			continue
		}
		create := "nil"
		if f.makers[name] {
			create = "New" + name
		}
		fmt.Fprintf(&body, "\tphantom_runtime.Register[%s](%s, phantom_runtime.Class{\n", name, create)
		fmt.Fprintf(&body, "Name: %q, Doc: %q, Place: %s,\n", name, s.doc, place(s.place))
		fmt.Fprintf(&body, "Fields: []phantom_runtime.Field{\n")
		for _, field := range found.fields {
			doc := field.Doc
			if doc == nil {
				doc = field.Comment
			}
			for _, each := range field.Names {
				fmt.Fprintf(&body, "{Name: %q, Doc: %q, Place: %s},\n", each.Name, strings.TrimSpace(doc.Text()), place(each.Pos()))
			}
		}
		fmt.Fprintf(&body, "},\nMethods: []phantom_runtime.Method{\n")
		for _, method := range found.methods {
			fmt.Fprintf(&body, "{Name: %q, Doc: %q, Place: %s, Function: (*%s).%s, Parameters: []string{",
				method.Name.Name, strings.TrimSpace(method.Doc.Text()), place(method.Name.Pos()), name, method.Name.Name)
			for _, parameter := range method.Type.Params.List {
				if len(parameter.Names) == 0 {
					fmt.Fprintf(&body, "\"\",")
				}
				for _, each := range parameter.Names {
					fmt.Fprintf(&body, "%q,", each.Name)
				}
			}
			fmt.Fprintf(&body, "}},\n")
		}
		fmt.Fprintf(&body, "},\n})\n")
	}
	if body.Len() == 0 {
		return nil
	}
	return fmt.Appendf(nil, "// Code generated by Phantom Studio. DO NOT EDIT.\n\npackage %s\n\nimport phantom_runtime \"phantom\"\n\nfunc init() {\n%s}\n", f.name, &body)
}

func place(at token.Pos) string {
	position := files.Position(at)
	return fmt.Sprintf("phantom_runtime.Place{File: %q, Line: %d}", position.Filename, position.Line)
}
