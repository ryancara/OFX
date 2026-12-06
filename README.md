# OFX

Standalone OpenFX plugins. Auto Exposure is a CPU-only float32 RGBA filter for scene-referred photographic grading. It meters the current Source automatically during render and applies a uniform scene-linear exposure gain.

## Build and test

Use CMake 3.20 or newer and a C++17 compiler. The first configure downloads the pinned OpenFX headers and verifies the archive hash. To build offline, pass `-DFETCHCONTENT_SOURCE_DIR_OPENFX=/path/to/pinned/openfx`.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

You can also configure `plugins/AutoExposure` directly. The build creates `build/AutoExposure.ofx.bundle`. The provisional macOS deployment target is 15.0 for both configure entry points. GitHub Actions builds and tests on Linux and native Apple Silicon, verifies the Mach-O deployment target, and uploads a ZIP containing the ad hoc signed macOS bundle.

## Install and evaluate

- **DaVinci Resolve on macOS**. Download the Apple Silicon artifact from the PR's Actions run. Extract the inner ZIP if GitHub wraps the artifact in a ZIP. Quit Resolve, copy the complete `AutoExposure.ofx.bundle` to `/Library/OFX/Plugins/` and reopen Resolve. On the Color page, look for **Auto Exposure** in the OpenFX library under **Colour**. This build is for Resolve running natively on Apple Silicon.
- **RawNode**. Start with the same macOS bundle and system OFX directory. Relaunch RawNode and select Auto Exposure from its OFX filter list. For a per-launch search directory, run `OFX_PLUGIN_PATH=/path/to/plugins /Applications/RawNode.app/Contents/MacOS/RawNode` from Terminal. Use a float RGBA input in one of the listed scene-referred encodings and choose that encoding in the filter. [RawNode OFX installation guide](https://github.com/ryancara/RawNode#installing-ofx-plugins)
- **Photographic evaluation**. Put Auto Exposure early in the grading graph, after any transform needed to produce the selected scene-referred input encoding and before creative grades or a display transform. Use several stills with different exposures in the same grading workflow. Compare all three metering strategies with each mean on high-key, low-key, saturated concert, backlit and letterboxed frames. Use a fixed viewer transform, record preview and full-resolution export settings, and compare the two at matching downstream settings. Keep automatic strength and maximum correction fixed during metering comparisons. Set strength to zero to isolate manual compensation.
- **Downstream render check in Resolve**. Quit Resolve and launch it from Terminal with the opt-in trace below. Warm up a still, then change only a downstream node. Compare new `AutoExposure render` lines for that instance, time and window with the idle baseline and with a change to the Auto Exposure node itself. Record Resolve version, proxy and cache settings and repeat with the intended working settings. A trace line records invocation of the render action. Some application configurations may redirect the process's diagnostic stream.

```sh
OFX_AUTO_EXPOSURE_TRACE=1 \
  "/Applications/DaVinci Resolve/DaVinci Resolve.app/Contents/MacOS/Resolve" \
  2> /tmp/auto-exposure-resolve.log
```

The owner confirmed that the initial build loads, functions and feels responsive in Resolve. Repeat the photographic and downstream render checks on the corrected build. RawNode and other macOS runtime versions still need application testing. The automated integration test uses a simulated OFX host.

- [Processing contract and provenance](plugins/AutoExposure/docs/Processing.md)
- [Validation, outliers and performance](plugins/AutoExposure/docs/Validation.md)
