# Plugins

Every directory here with a `plugin.toml` is a plugin. The build finds it by itself,
and gives it a `PH_ENABLE_<ID>` option. Each plugin's README lists its dependencies
and build flags.

## A plugin's files

```text
plugins/PhantomFoo/
  plugin.toml        identity and dependencies, read by the build and the engine
  CMakeLists.txt
  conanfile.py       only with third-party libraries
  conan/recipes/     only for Conan recipes of its own
  src/               every src/*.cpp is compiled into the module
  test/              optional; built when it has a CMakeLists.txt
  assets/ resources/ licenses/   optional; copied into the bundle
  README.md
```

`plugin.toml`:

```toml
[plugin]
id = "Foo"                 # PH_ENABLE_FOO, target PhantomFoo, bundle plugins/Foo/
name = "Foo"
version = "0.1.0"
module = "Foo"             # the reflection module its types register under
api = "1"                  # PH_PLUGIN_ABI_EPOCH of the engine
author = "..."
description = "One sentence, shown in the plugin list."
category = "Hardware"      # Media, Hardware, Data, Physics, AI, Vision, ...
default_enabled = false

# Where it builds and when CI builds it; the engine does not read this.
[build]
platforms = ["windows-x64"]  # leave out for all: linux-x64, linux-arm64, windows-x64,
                             # macos-arm64. Elsewhere it has no PH_ENABLE_ option.
requires = ["sdk:FOO_SDK_DIR"]  # what CI would need, for whoever reads it
ci = "changed"   # pr: with every change to the engine (light, no heavy dependencies)
                 # changed: when it changes, and every night (the default)
                 # manual: only when asked (an SDK CI does not have)

# Optional: another plugin it needs. link = true links that plugin's library
# and turns it on with this one.
[[depends]]
id = "CPeriphery"
link = true

# Optional, and rarely needed: a licence the build cannot find (code copied
# into src/, say). What the plugin's conan packages and vendored libraries are
# licensed under is added to the bundle by the build (see below).
[[license]]
name = "foo-lib"
spdx = "MIT"
file = "licenses/foo-lib/LICENSE"  # in the bundle: ship it in licenses/

# Optional: files the plugin makes inside a project that an export carries,
# relative to the project. {platform} is the platform exported for.
[export]
project_files = [".phantom/foo/{platform}"]

# Optional: Python packages the plugin's scripts import. Needs [[depends]]
# id = "Python". At build time the Python that plugin carries installs the
# lock file (pip --require-hashes, binary wheels only) into the bundle's
# site_packages folder, which scripts can then import.
[extensions.python]
site_packages = "python"
requirements = "python-requirements.txt"
```

The lock file pins every package, its dependencies included, with hashes for
each platform:

```sh
uv pip compile requirements.in --generate-hashes --universal \
    --python-version 3.15 -o python-requirements.txt
```

`CMakeLists.txt`:

```cmake
cmake_minimum_required(VERSION 3.27)
project(PhantomFoo CXX)

ph_plugin_begin(Foo)          # leaves here when PH_ENABLE_FOO is OFF

if(PH_USE_CONAN)
    ph_conan_install()        # installs conanfile.py into build/conan/plugins-PhantomFoo
endif()
find_package(foo CONFIG REQUIRED)

ph_add_plugin(Foo LINK foo::foo)
```

`ph_add_plugin` builds the module into `build/bin/plugins/Foo/` with the manifest,
the shared libraries it needs and their licences. Pass `NO_VENDOR_DEPS` when it
uses only the engine.

The bundle credits everything it carries, so a `.phplugin` is complete on its own:
every package of the plugin's conan install (static or shared, build tools
excepted) and every vendored library with a `licenses/` folder above it. Their
texts go to `licenses/third_party/<name>/` and a `[[license]]` for each is appended
to the bundle's `plugin.toml`, which the editor lists in Settings > Plugins and
Help > About > Licenses. An SDK whose licence sits elsewhere is named with
`LICENSES <name>=<file or folder>` (see PhantomNDI).

`conanfile.py`:

```python
from conan import ConanFile
from conan.tools.cmake import CMakeDeps


class PhantomFooConan(ConanFile):
    settings = "os", "compiler", "build_type", "arch"

    def requirements(self):
        self.requires("foo/1.2.3")

    def generate(self):
        CMakeDeps(self).generate()
```

`src/PhFooPlugin.hpp` and `.cpp`:

```cpp
#pragma once

#include "core/PhObject.hpp"
#include "plugin/PhPlugin.hpp"

class PhFooPlugin : public PhPlugin, public PhObject {
public:
  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhFooPlugin)
```

```cpp
#include "PhFooPlugin.hpp"

#include "reflection/PhReflection.hpp"

bool PhFooPlugin::initialize() { return true; }

void PhFooPlugin::finalize() {}

PH_REGISTRATION {
  PhType<PhFooPlugin>("FooPlugin")
      .module("Foo")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhFooPlugin::initialize)
      .method("finalize", &PhFooPlugin::finalize);
}
```

Reflected types (resources, components, graph nodes) register with `.module("Foo")`
and are available as soon as the module is loaded. Providers (physics, ML, AI, ...)
are added in `initialize()`. Everything the plugin registered or started (types,
callbacks, threads) must be returned in `finalize()`, before the module is unloaded.

Build:

```sh
cmake -B build -DPH_ENABLE_FOO=ON
cmake --build build -j12
```

## Adding a plugin to this repository

1. Create `plugins/Phantom<Id>/` as above, with a `README.md` in the same form as
   the others.
2. Add it to `plugins/.gitignore`, which ignores everything not listed:

   ```gitignore
   !PhantomFoo/
   !PhantomFoo/**
   ```

3. Put a Conan recipe that conan-center lacks in `PhantomFoo/conan/recipes/<name>/`.
   A library several plugins share goes in `plugins/conan/recipes/` and is
   configured once in `plugins/conan/phantom_shared.py`.
4. Write tests in `test/` (see any plugin's `test/CMakeLists.txt`) and run them
   with `ctest`.
5. Check that its dependencies' licences allow shipping with this repository's
   (Apache-2.0). An SDK that may not be redistributed is not committed: the plugin
   finds it on the build machine, as PhantomDeckLink and PhantomEDSDK do.

## Developing a closed plugin

Phantom Studio is Apache-2.0, so a plugin may be closed source. Its dependencies'
licences still apply.

1. Keep the plugin in its own repository and clone it into `plugins/`. It is
   ignored by `plugins/.gitignore`, and the build picks it up like any other.
   Do not add it to the whitelist.
2. Choose an `id` no other plugin uses. When two bundles share an id, the one
   that comes with Phantom Studio wins.
3. Build it in a tree at the same version as the Phantom Studio it will run in,
   with the same compiler and build type (Release). The engine refuses a module
   whose plugin API, compiler or build type differs, and plugins share C++ types
   with the engine, so rebuild for each release and for each platform.
4. Package the bundle:

   ```sh
   tools/plugin/package.py build/bin/plugins/Foo -o dist/
   ```

   This makes `dist/Foo-0.1.0-linux-x64.phplugin`, a zip of the bundle.
5. To install, extract it into one of the folders the engine searches:
   - `plugins/` beside the Phantom Studio executable
   - the user's plugin folder: `~/.local/share/PhantomStudio/plugins/` on Linux,
     the same `PhantomStudio/plugins/` under the platform's application data
     folder elsewhere

   Plugins are found at startup, so restart Phantom Studio, then turn it on in the
   project's Settings > Plugins.

A project exported to run on its own carries the bundles of the plugins it uses,
closed ones included.
