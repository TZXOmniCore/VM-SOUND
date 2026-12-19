# VM SOUND — desktop UI host

The Windows desktop target embeds the existing `ui/` frontend in a native Win32
window through Microsoft Edge WebView2. The HTML, CSS, and JavaScript files remain
the source of truth for the visual interface; they are copied beside the executable
without a layout rewrite.

## Build

Use Visual Studio 2022 Build Tools with the Desktop development with C++ workload,
CMake 3.25 or newer, and Windows SDK.

```powershell
cmake -S . -B build -A x64 -DVMSOUND_BUILD_TESTS=ON -DVMSOUND_BUILD_DESKTOP_APP=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

CMake downloads the pinned `Microsoft.Web.WebView2` NuGet package
(`1.0.4402.50`) into the build directory and links the x64 static loader library.
The package is a build dependency; it is not copied into the source tree.

The desktop bundle is:

- `build/Release/vmsound_desktop.exe`
- `build/Release/ui/index.html`
- all CSS and JavaScript assets under `build/Release/ui/`

The native host intentionally has no second title bar or minimize/maximize/close
buttons. The original HTML title strip remains, including its properties-panel
toggle. The title strip's empty area is the native window drag region.

## Runtime prerequisite

The target uses the installed Microsoft Edge WebView2 Runtime (Evergreen). A machine
without that runtime must install it before launching the desktop executable. The
runtime is separate from the WebView2 SDK used at build time.

## Scope boundary

This change embeds the existing frontend faithfully; it does not convert its
browser-preview audio implementation into the C++ WASAPI engine. The existing UI
README documents which preview functions are browser-only. Native audio-engine
command binding is a separate integration task and must not be represented as
completed by this host alone.
