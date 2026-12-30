# xbuild

A cross-platform Xcode alternative.

## Quick Start

### 1. Install and see the help

**From source (Linux and macOS).** You need CMake 3.20+ and a C++17
compiler. The build also needs `swiftc`/`clang` on `PATH` at *run* time,
since the native builder compiles with the command-line toolchain. Device
features (listing, install, signing, secrets) are loaded at run time from
[simpleidevice](https://github.com/GoldensHQ/simpleidevice); no Rust toolchain
or build-time dependency on it is required.

```bash
./scripts/build.sh
cp build/bin/xbuild ~/.local/bin/   # or anywhere else on your PATH
```

**Prebuilt.** The `Package` workflow builds an AppImage on Linux and a DMG on
macOS for every `v*` tag (and on manual runs); download them from the run's
artifacts.

```bash
# Linux
chmod +x xbuild-*-x86_64.AppImage
./xbuild-*-x86_64.AppImage version

# macOS
hdiutil attach xbuild-*-macos-*.dmg
sudo cp /Volumes/xbuild*/bin/xbuild /usr/local/bin/
hdiutil detach /Volumes/xbuild*
```

Running `xbuild` with no arguments prints the command list:

```bash
xbuild              # usage and every command
xbuild version
xbuild doctor       # platform, backends, settings path, recorded SDK
xbuild settings     # settings file location and its full contents
xbuild sdk list     # SDKs installed in xbuild's SDK folder
```

### 2. Write a project file

xbuild builds XcodeGen specs, so a new project is a `project.yml` next to your
sources — plain text, no Xcode needed, and xbuild generates the `Info.plist`
from the `info` section:

```
MyApp/
  project.yml
  Sources/App.swift
```

```yaml
name: MyApp
options:
  bundleIdPrefix: com.example
  deploymentTarget:
    iOS: "17.0"
targets:
  MyApp:
    type: application
    platform: iOS
    sources: [Sources]
    info:
      properties:
        UILaunchScreen: {}
```

```swift
import SwiftUI

@main
struct MyApp: App {
  var body: some Scene {
    WindowGroup { Text("Hello from xbuild") }
  }
}
```

`xbuild new MyApp` scaffolds exactly this layout for you (`xbuild new MyApp
--path ~/src` picks the folder). `xbuild inspect MyApp` reports what it
detected (`xcodegen`, format `project.yml`) before you build. The supported spec fields — deployment
targets, per-configuration settings, resources, extensions, frameworks,
pre/post build scripts — are listed under [XcodeGen projects](#xcodegen-projects).

An `.xcodeproj` is only a fallback: xbuild can read an existing
`project.pbxproj` (or Xcode 27's `project.xcproj`) and build it, but that format
is Xcode's own, is not meant to be edited by hand, and features such as scheme
generation still need Xcode. Author new projects as `project.yml`.

### 3. Install an SDK and build your first app

Building for iOS needs an iPhoneOS SDK. `xbuild sdk install` accepts a download
(`.xip`, `.zip`, `.tar.*`) or an existing `.sdk` directory, unpacks it into
xbuild's SDK folder and records it in settings:

```bash
xbuild sdk install ~/Downloads/iPhoneOS26.5.sdk.xip
xbuild sdk list
xbuild doctor        # the "sdk:" line is what builds will use
```

Then build the project folder (the one containing `project.yml`):

```bash
xbuild build MyApp
xbuild build MyApp --release --derived-data build/out
xbuild build MyApp --release --ipa            # also package an .ipa
```

Products land in the derived data folder, by default
`MyApp/build/xbuild-derived/Build/Products/<Configuration>-iphoneos/`:

```
MyApp/build/xbuild-derived/Build/Products/Debug-iphoneos/MyApp.app
```

For a specific SDK, pass `--sdk /path/to/iPhoneOS26.5.sdk` or set
`XBUILD_SDK`; otherwise xbuild uses the SDK recorded by `xbuild sdk install`.
The result is unsigned. To put it on a device:

```bash
xbuild devices
xbuild sign MyApp.app --p12 identity.p12 --profile profile.mobileprovision
xbuild install MyApp.app --udid <device-udid>
```

Signing uses simpleidevice's zsign engine. Identity signing needs both a
PKCS#12 file and a provisioning profile (zsign takes the team ID and
entitlements from the profile); use `xbuild sign MyApp.app --adhoc` for an
ad-hoc signature without an identity.

## Commands

```bash
xbuild version
xbuild doctor
xbuild new MyApp                     # minimal SwiftUI Hello World (project.yml)
xbuild inspect path/to/Project.xcodeproj
xbuild inspect path/to/project.yml    # XcodeGen (directory also works)
xbuild inspect path/to/package        # SwiftPM or Cargo
xbuild build path/to/package --release
xbuild run path/to/package --release
xbuild devices
xbuild sign App.app --p12 identity.p12 --profile profile.mobileprovision
xbuild sign App.app --adhoc              # ad-hoc signature, no identity
xbuild install App.app --udid <device>   # or a signed .ipa
xbuild install App.app --udid <device> --p12 identity.p12 --profile profile.mobileprovision
xbuild secret set com.example.xbuild token   # reads stdin when omitted
xbuild secret get com.example.xbuild token
xbuild settings                              # paths + all settings as JSON
xbuild settings set sdk.ios ~/SDKs/iPhoneOS26.5.sdk
xbuild sdk install ~/Downloads/iPhoneOS26.5.sdk.xip
xbuild sdk list
```

`inspect` reports the project kind, on-disk format (`pbxproj`, Xcode 27.2
`xcproj`, XcodeGen `project.yml`, or an Xbuild Project File), source count,
and which languages are present. `build` dispatches to SwiftPM, Cargo, an
`.xcodeproj`, an XcodeGen `project.yml`, or an Xbuild Project File. A
directory containing `project.yml` (or `project.yaml`) is detected as an
XcodeGen project by default.

For an Xcode project, `xbuild` uses a single path: the native planner (no
Xcode). `native_build.cpp` parses `project.pbxproj`, merges project/target
settings, runs shell-script phases, compiles Swift/Objective-C/C with
`swiftc`/`clang` from the command-line toolchain against the selected iPhoneOS
SDK, links, and assembles the `.app`, `.appex`, `PlugIns` and embedded
frameworks. Xcode and `xcodebuild` are never invoked.

```bash
# Only an iPhoneOS SDK and command-line build tools are needed.
xbuild build ios/Henge.xcodeproj \
  --derived-data build/xbuild-derived
```

Native resource compilation:

- `.xcstrings` string catalogs are compiled to `<lang>.lproj/<catalog>.strings`
  and `.stringsdict` (plurals) without `xcstringstool` (`string_catalog.cpp`).
- App icons are compiled with the vendored
  [GoldensHQ/coreui-car](https://github.com/GoldensHQ/coreui-car) writer:
  `.icon` documents (layered Icon Composer) or `AppIcon.appiconset` produce
  `Assets.car`, loose home-screen PNGs and the matching `CFBundleIcons` keys
  (`scripts/compile_xcassets.py`).
- Non-icon asset sets and Interface Builder files still need `actool`/`ibtool`;
  they are skipped. The product is unsigned (`CODE_SIGNING_ALLOWED=NO`).

## XcodeGen projects

`xbuild build path/to/project.yml` (or the containing directory) builds a
XcodeGen spec directly — no `xcodegen` binary and no generated `.xcodeproj`
needed. The native planner reads the YAML spec and maps it onto the same
compile/link/bundle pipeline as `.xcodeproj` builds.

Supported spec fields include:

- `name`, `options.bundleIdPrefix`, `options.developmentLanguage`, and
  `options.deploymentTarget` / per-target `deploymentTarget`;
- `settings` (`base` and per-configuration `configs`), merged project-wide and
  per target;
- `targets` with `type` (`application`, `app-extension`, `framework`,
  `static-library`, `dynamic-library`, `bundle`, `tool`) and `platform: iOS`;
- `sources` / `resources` entries (plain paths or `path` maps with `excludes`,
  `buildPhase: resources`, and `type: folder`), expanded recursively;
- `info` (`path` or generated `properties` plist), `dependencies` (`target`,
  `framework`, `sdk`), and `preBuildScripts` / `postBuildScripts`;
- YAML anchors/aliases, merge keys, flow collections, and block scalars.

`project.yml` builds always use the native path. Extensions are built before
apps and embedded under `PlugIns`; target frameworks are linked and embedded
under `Frameworks`. Apple platform targets other than iOS and test bundles are
skipped. XcodeGen features that need Xcode itself (scheme generation, package
resolution, Interface Builder/non-icon asset compilation) remain unsupported.

## Xbuild Project Files

A project file can also be an Xbuild Project File: a YAML file with a
top-level `xbuild_version: <n>` key. xbuild detects it in a project
directory: any `.yml`/`.yaml` file whose root map has the key, or a file
named `xbuild.yml` / `xbuild.yaml`. The version must be an integer. For
`xbuild_version` files, `inspect` reports the version in the `xbuild_version`
field of its JSON.

The rest of an Xbuild Project File uses the same schema as an XcodeGen
`project.yml` spec (targets, sources, resources, dependencies, settings),
which is what projects with complex multi-language targets need: targets
that compile Swift, Objective-C, C and C++ sources, with target,
framework, sdk and package dependencies.

`xbuild build <path>` finds the Xbuild Project File and builds it with the
same native planner as an XcodeGen spec.

## Settings and SDKs

`xbuild settings` keeps a small JSON document at
`~/Library/Application Support/xbuild/settings.json` on macOS,
`$XDG_CONFIG_HOME/xbuild/settings.json` (or `~/.config/xbuild/settings.json`)
on Linux, and `%APPDATA%/xbuild/settings.json` on Windows. Override the location
with `XBUILD_SETTINGS_DIR`.

`xbuild sdk install <archive>` expands an SDK archive (`.xip`, `.zip`,
`.tar`/`.tar.gz`/`.tar.xz`/`.tar.bz2`) into the SDK folder
(`~/Library/Application Support/xbuild/SDKs` on macOS, `~/.local/share/xbuild/sdks`
on Linux, override with `XBUILD_SDK_DIR`), installs the newest build of each
platform it contains and records the path in settings (`sdk.ios` for an
iPhoneOS SDK). `.xip` archives are unpacked natively on Linux as well as through
Apple's `xip` tool on macOS. Passing an existing `.sdk` directory links it into the folder
instead of copying it. The native builder uses that recorded SDK when
`--sdk` and `XBUILD_SDK` are not set, so an extracted SDK is all a build needs.

Secret storage uses simpleidevice's system keyring: the macOS Keychain,
[libsecret](https://wiki.gnome.org/Projects/Libsecret) (GNOME Keyring, KWallet,
KeePassXC) on Linux, and Credential Manager on Windows. `xbuild doctor`
reports the active backend; when simpleidevice has no keyring backend in its
build, the secret commands fail with a diagnostic.

Device services are loaded at run time from `libsimpleidevice-1.0` built by
simpleidevice (older simpleidevice builds used the `libimobiledevice-1.0`
name). Override the lookup with `XBUILD_DEVICE_LIB` pointing at the library;
xbuild also checks the usual Homebrew/MacPorts locations and
`~/simpleidevice/build/src/.libs`.

## Build

Requires CMake 3.20+ and a C++17 compiler. On Linux, unpacking `.xip`
archives also requires the liblzma and zlib development packages
(`liblzma-dev` and `zlib1g-dev` on Debian/Ubuntu).

```bash
./scripts/build.sh
```

Outputs:

- `build/lib/libxbuild_core.a`
- `build/lib/libxbuild_apple.a`
- `build/bin/xbuild`

## License

xbuild is licensed under the GNU General Public License, version 3 or later
(`GPL-3.0-or-later`). See `LICENSE`.
- `vendor/coreui-car` is GPL-3.0-or-later (`vendor/coreui-car/LICENSE`).
- `vendor/simpleidevice` is LGPL-2.1-or-later (`vendor/simpleidevice/COPYING.LESSER`).

## Credits
- xtool for reference code
- simpleidevice for device services, signing and the system keyring
