# Phantom Studio

Phantom Studio is an integrated platform that connects sensing, simulation and
hardware. Scenes are built from 3D scenes, 2D scenes and node graphs, and can run
on their own together with LLMs. Beyond robotics, it applies to projection
mapping, live production and AR, art installations, industrial operations and
other fields.

![Phantom Studio](docs/images/screenshot.png)

## Platforms

- Windows x64
- macOS arm64
- Linux x64
- Linux arm64 (Raspberry Pi, Jetson)

## Roadmap

| Stage | Goal |
|---|---|
| **Alpha (current)** | **Developers can accomplish tasks by modifying the engine and plugin source code.** |
| Beta | Developers can accomplish tasks using the editor and scripts. |
| Production | Non-developers can easily accomplish tasks using dedicated workbenches. |

## Status

- **Design**: the overall design is in place, with room for improvement.
- **API**: not yet refined. Feedback from many users is needed.
- **Compatibility**: not guaranteed between versions until 1.0.
- **Documentation**: there is no API documentation yet.
- **Tasks**: some tasks can be done through the editor and scripts.

| Task | Status |
|---|---|
| Robot operation | In development |
| Projection mapping | Production ready |
| Live production AR | Not tested |

## Building

Requirements:

- A C++20 compiler
- CMake 3.27 or later
- Conan 2
- Python 3.11 or later

```sh
git clone --recursive https://github.com/birgod/phantom-studio.git
cd phantom-studio
conan profile detect
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Conan runs during configure and builds the dependencies it has no binaries for, so
the first build takes a while. The editor is `build/bin/PhantomStudio`, and the
player for exported projects is `build/bin/PhantomRuntime`.

Options:

- `-DPH_ENABLE_<PLUGIN>=ON` builds a plugin; see [plugins/](plugins/README.md)
- `-DPH_USE_SYSTEM_QT=ON` uses the system's Qt 6 instead of Conan's
- `-DPH_ENABLE_TESTING=OFF` skips the tests (run them with `ctest` in `build/`)

## Exporting a project

**File > Export Project…** makes a project into something that runs without the editor:

- **Application**: a program of its own, with its own name, icon and settings folder; on macOS, `<name>.app`. It runs its own project and no other, and closing its last window ends it. Give the whole folder to whoever runs it. It runs on the system it was exported on: export on each one you need.
- **Folder**: `PhantomRuntime` with the project beside it, and `export.toml` saying what was shipped and why.

An application starts what the project opens at launch, and shows what its scenes send to an output. Its scenes, settings, pictures, 3D models and fonts are in one file, `project.phpack`; movies, scripts, models that a plugin reads in its own way (VRM, URDF, MuJoCo) or that come in variants (USD), and other files that are opened by their path stay as they are in `project/`. Nothing is written to it: what changes where the application runs is kept in its settings folder, and removing that brings back what was shipped. Passwords and keys (**Settings > Credentials**) are never in it: give them where it runs, with `--secret <name>=<secret>` or the variable `PH_SECRET_<NAME>`.

The pack is encrypted, and **Encryption** in the export dialog says where its key is:

- **Key in the Application** (the default): the application runs anywhere as it is. This keeps out whoever looks into its files, not someone who takes the program apart: what a program can read by itself, a determined person can read too.
- **Key in a File**: the key is written into `<name>.phkey` beside the exported folder. The application starts only where it is given that, as a file beside the program (on macOS beside the `.app`) or in its settings folder, as the secret `project-key`, or as the variable `PH_SECRET_PROJECT_KEY`. Send the key by another way than the application, and keep it: a later export into the same place uses it again, so that machines that have it go on.
- **None**: the pack keeps the project together and out of sight, no more.

What stays beside the pack in `project/` is not encrypted; the export lists it.

Some assets from asset sites are under a licence that asks that nobody can take them out of the work they are used in (BlendKit's Royalty Free models). A project with one of them is exported as an application only if it is packed, encrypted and without **remote management**, and the export stops if such an asset would stay beside the pack, for example because a script opens it by its path. As a **Folder** it is exported with a warning: that is for your own use, not to be handed on. Assets that are not for commercial use (Creative Commons NC, from Sketchfab) stop no export: a warning and `credits.txt` name them.

3D models are in the pack as the engine reads them, without the files they were made of. With **Compress the textures of 3D surfaces for the GPU** (on by default), pictures that only materials use, and those of models, are in it as the GPU takes them. They need a quarter of the GPU's memory and load faster, and they have mipmaps: a surface seen from afar shimmers less than in the editor, unless the picture has its **Mipmaps** on there too. The pack can become larger, above all where the pictures were JPEGs. Pictures used in 2D, in a user interface or in a graph stay as they are. A picture's **Compression** says otherwise for that one: **None**, or **Color**, **Normal** or **Data** for what it is on a surface.

To hang an application in a new place, press **Ctrl+F10** on its window, or start it with `--setup`. A page opens in the browser of that machine to choose the screen or device of each output and the sound's, and to fit warps and edge blends to the projectors. Nothing else of the show can be changed there, and what is set stays when a new version of the application is put in its place. Turn it off with **Let its outputs be set up on site** in the export dialog.

To hand the application on in one file, there is one more option, named after what it makes there. The key of an application that has it in a file is never in that file.

On Windows, **Make an installer** puts the application into one more file beside its folder, `<name>-<version>-setup.exe`. It installs for the user who runs it, without an administrator, with an entry in the Start menu and one in **Settings > Apps**, takes the place of an earlier version, and removes only what it installed: settings stay. With `/S` it does so without asking. It holds 2 GB at most, and is made with [NSIS](https://nsis.sourceforge.io), which has to be on the computer that exports.

On macOS, **Make a disk image** makes `<name>-<version>.dmg`, out of which the application is dragged into Applications.

On Linux, **Make an archive that installs it** makes `<name>-<version>.tar.gz`. Unpacked, the application runs from there, or `./install.sh` puts it into `~/.local/opt` and the menu for the user who runs that, in the place of an earlier version. `./install.sh --remove` removes what was installed and nothing else. The libraries of the system that Phantom Studio's own package asks for have to be there.

On Windows, **Sign it** signs the application's programs that nobody has signed yet, and the installer, so that Windows says whose they are. The certificate is this computer's, never the project's: give its thumbprint in **Settings > Signing**, or, for one in a file or with a service, the tool and its arguments (`{file}` is the file, `{secret:name}` a password from **Settings > Credentials**). It needs `signtool` from the Windows SDK, or that other tool.

On macOS an application is always signed, but by nobody in particular: whoever downloads it has to allow it in **System Settings > Privacy & Security** before it opens. **Sign it** signs it as yours. That needs an Apple developer account: give the name of its certificate (`Developer ID Application: …`) in **Settings > Signing**, and, for Apple to notarize it, which takes minutes and Xcode, the profile you made with `xcrun notarytool store-credentials`.

From a terminal: `PhantomRuntime <project> --export <folder> [--as application|folder]`.

## License

Apache License 2.0. See [LICENSE](LICENSE). Redistributions, including software
built on Phantom Engine, must carry the attribution in [NOTICE](NOTICE).
