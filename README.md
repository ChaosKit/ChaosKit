<p>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/brand/chaoskit-logo-dark.png">
    <source media="(prefers-color-scheme: light)" srcset="assets/brand/chaoskit-logo-light.png">
    <img alt="ChaosKit" src="assets/brand/chaoskit-logo-light.png" width="300">
  </picture>
</p>

ChaosKit is a set of libraries and tools to generate pictures with [iterated function systems](https://en.wikipedia.org/wiki/Iterated_function_system). In particular, ChaosKit is inspired by [Fractal Flames](https://en.wikipedia.org/wiki/Fractal_flame) and supports generating a superset of them.

![Screenshot of the ChaosKit UI](screenshot.png)

## How to build

To build ChaosKit, you need the following:

-   a C++17 compiler (Clang, GCC, MSVC 2019+)
-   CMake 3.28 or newer
-   [Ninja](https://ninja-build.org/) (recommended) or Make

To build the UI, you need additionally the following:

-   Qt 6
-   [protobuf](https://github.com/protocolbuffers/protobuf)
-   [direnv](https://direnv.net/) (optional, recommended for managing local Qt/toolchain paths)

### Environment Setup

If Qt or your toolchains are installed in non-standard directories, configure `.envrc`:

```bash
cp .envrc.sample .envrc
# Edit .envrc to set your QT_DIR (e.g. ~/Qt/6.12.0/macos)
direnv allow
```

### Building with CMake Presets

ChaosKit provides `debug` and `release` presets in `CMakePresets.json`:

```bash
# Configure (debug or release)
cmake --preset debug

# Build
cmake --build --preset debug

# Run tests
ctest --preset debug
```

The UI executable will be at `build/debug/ui/ChaosKit` (or `build/release/ui/ChaosKit`).

## Organization

The project is organized like a [monorepo](https://en.wikipedia.org/wiki/Monorepo), mostly because it was easier for me to build it like this. There are multiple subfolders that correspond to different libraries:

-   `assets/brand` — ChaosKit logo sources (`.pbtxt`/`.ck`), simplified flat SVG mark, multi-resolution app icons (`.icns`, `.ico`, PNGs), and README/social artwork
-   `ast` — internal [AST](https://en.wikipedia.org/wiki/Abstract_syntax_tree) representation of function systems and helpers to define them in C++ code
-   `core` — everything you need to evaluate the AST and gather the outputs in a buffer to eventually turn into a picture
-   `library` — definitions of various formulas (non-linear transformations) and coloring methods expressed in the AST
-   `state` — a standalone state management library, loosely inspired by [Redux](https://redux.js.org/), but turned out nothing like it. Supports compile-time validation of has-one and has-many relationships between structures.
-   `stdx` — exports `std::optional` for older Apple Clang compilers
-   `ui` — QML-based GUI to edit and render Fractal Flames, including Protocol Buffer persistence (`ui/storage`) and Qt data models (`ui/models`)

Domain terminology is documented in [GLOSSARY.md](GLOSSARY.md), and architectural decisions are recorded in [`docs/adr/`](docs/adr/).

## License

I need to formalize this one day, but this is the intent:

Code under the `ui` directory is licensed under the [GPLv3](https://www.gnu.org/licenses/gpl-3.0.html).

All other code is licensed under the [Apache 2.0 license](https://www.apache.org/licenses/LICENSE-2.0).
