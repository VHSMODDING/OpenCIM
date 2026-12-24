# Contributing

## Legal rules

These rules protect the project. A contribution that breaks one is refused.

- Never commit a file of the original game, or anything converted from one. This includes screenshots of its textures
  and copies of its scripts.
- Do not use or describe decompiled code of the original program. Formats are studied from the data files only.
- Do not help anyone to obtain the game without buying it, to bypass its protection, or to use add-ons they do not own.
- State the origin and licence of any code that you did not write.

## Building from source

Players download OpenCiM from the [releases](https://github.com/VHSMODDING/OpenCIM/releases); building is only needed to work on it. You need CMake 3.24+, a C++20 compiler, Git and, for the first build, Internet access: the build downloads SDL3, Dear ImGui, miniaudio and doctest. Run the commands below from the repository root.

### macOS

Install Apple's Command Line Tools and CMake if needed, then run from the repository root:

```sh
xcode-select --install
./scripts/build.sh
./build/opencim
```

### Linux

On Debian or Ubuntu, install the development packages first:

```sh
sudo apt install build-essential cmake git zlib1g-dev libgl1-mesa-dev libx11-dev libxext-dev \
  libxrandr-dev libxcursor-dev libxfixes-dev libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev \
  wayland-protocols libegl1-mesa-dev libdbus-1-dev libudev-dev
```

Then build and launch:

```sh
./scripts/build.sh
./build/opencim
```

### Windows

Install Git, CMake 3.24+ and Visual Studio 2022 (or its Build Tools) with the **Desktop development with C++** workload, including MSVC and the Windows SDK. Open **Developer PowerShell for VS 2022** in the repository root, then build for x64 and launch:

```powershell
.\scripts\build.ps1 -A x64 -DOPENCIM_BUNDLED_ZLIB=ON
.\build\Release\opencim.exe --original-ui
```

The script downloads the dependencies, including zlib, and runs the tests. A graphics driver with OpenGL 4.1 support is required.

The build scripts also run the test suite. To configure and build manually:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

## Releases

Before tagging, use a build with the game and its extensions installed.
The following check fails when an installation test reports missing files.
Use a fresh staging directory to detect missing package files.

```sh
cmake -S . -B build -DOPENCIM_REQUIRE_INSTALLATION=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --no-tests=error --output-on-failure
cmake --install build --config Release --prefix build/stage
cmake -E chdir build/stage cmake -P ../../cmake/CheckInstall.cmake
```

Set `OPENCIM_REQUIRE_INSTALLATION=OFF` for development without game files.

A tag `vX.Y.Z` pushed to GitHub runs `.github/workflows/release.yml`: it builds `OpenCiM.app` for Apple Silicon and Intel, and Windows and Linux x64 folders, each with `content`, and publishes them with the notes of `.github/release-notes.md`. Update the version in `CMakeLists.txt` and the notes before tagging.

For notarized macOS builds, the release maintainer can run `bash scripts/setup-macos-signing.sh v1.0.0` from the repository. It creates a certificate request if needed, guides the maintainer through obtaining a Developer ID Application certificate and an Apple app-specific password, sets encrypted GitHub Actions secrets, and rebuilds the selected release. An existing certificate can be supplied as the first argument (`.p12`). The workflow signs both executables with the hardened runtime, notarizes and staples the app before packaging. If signing credentials have yet to be configured, the macOS builds use ad hoc signatures.


## Facts about formats

Do not guess. Each statement in `docs/formats` is one of:

- **verified**: say how, for example "true for all 29 maps";
- **assumed**: it looks right, but has not been proven;
- **unknown**.

The same applies to features: [COMPATIBILITY.md](COMPATIBILITY.md) calls something operational only after it was tested.

## Code

- C++20, 4-space indentation, names as in the surrounding code.
- `core`, `steam`, `vfs`, `formats` and `game` must not depend on SDL, OpenGL or ImGui.
- Parsers read through `ByteReader` and throw `FormatError` on bad data. They must never crash on a damaged file.
- Start each source file with `// SPDX-License-Identifier: GPL-3.0-or-later`.

## Tests

```sh
ctest --test-dir build --output-on-failure
```

- `unit` uses synthetic data built in `tests/Synthetic.h`. It runs anywhere, and in continuous integration.
- `installation` checks your own copy of the game, and is skipped when there is none. Run it after any change to a parser
  or to the placement of objects.

Add a test with each fix. Build once with `-DOPENCIM_WERROR=ON` before you open a pull request.

### Campaign regression checks

The [campaign tracker](docs/CAMPAIGN-VALIDATION.md) lists the 49 completed targeted
objectives and the remaining campaign coverage. Additional mode, coverage and
profit checks live in `tests/test_campaign.cpp`. Targeted installed-game tests
use `tests/CampaignFixture.h`, with a separate temporary profile for each objective. For example, with the original
game installed and a single-configuration build:

```sh
build/tests/opencim-tests --test-case='metro campaign objectives*,destination campaign petitions complete*'
```

Keep the original objective thresholds. Use construction, purchases, policies,
loans and actual passenger arrivals to complete them; do not assign objective
counters or completion states. Record the test scope in the tracker, including
whether tasks were offered in isolation or played in campaign order. A skipped
installation test is not a validation result; see the required-installation
release checks above.

### Local macOS packages

After building, run `bash scripts/package-macos.sh build` (or pass the Intel
build directory and an output directory). The script checks the configured
version, architecture, executables and dependency notices, creates the app
bundle and verifies its ad hoc signature. Archives are named `*-local.zip`;
they are not notarised. Use the release workflow for official signed packages.
The current release gate is documented in [1.0.0 validation](docs/RELEASE-1.0.0.md).
