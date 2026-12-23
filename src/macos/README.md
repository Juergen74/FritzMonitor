# macOS menu bar app

## Build

Install CMake 3.25 or newer and Xcode 26 at `/Applications/Xcode.app`, then run
from the repository root:

```bash
cmake -S . -B build/macos-release -DCMAKE_BUILD_TYPE=Release
cmake --build build/macos-release --parallel
ctest --test-dir build/macos-release --output-on-failure
```

This builds and ad-hoc signs `build/macos-release/FritzMonitor.app`. Quit a
running FritzMonitor before opening it.

## Good to know

- After a rebuild, macOS may ask once per keychain item whether FritzMonitor may
  use it (choose **Always Allow**), and **Launch at Login** may need to be
  switched on again.
- macOS sends `tel:` links to the copy of the app it registered. Open
  FritzMonitor from `/Applications` once, and delete copies in build folders if
  links go to the wrong one.
- The keychain items are named "FritzMonitor: phone password" and
  "FritzMonitor: FRITZ!Box login". The phone for dialing is kept in the app's
  defaults.
