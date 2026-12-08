// swift-tools-version: 6.0

import Foundation
import PackageDescription

let packageURL = URL(fileURLWithPath: #filePath).deletingLastPathComponent()
let libDir = packageURL.appendingPathComponent("../build/lib").standardized.path

var linkerSettings: [LinkerSetting] = [
    .unsafeFlags([
        "-L", libDir,
        "-lxbuild_core",
        "-lxbuild_security",
        "-lxbuild_apple",
    ])
]

#if os(macOS)
linkerSettings.append(.unsafeFlags(["-lc++"]))
#else
linkerSettings.append(.unsafeFlags(["-lstdc++"]))
#endif

#if os(macOS)
linkerSettings.append(.linkedFramework("Foundation"))
linkerSettings.append(.linkedFramework("CoreFoundation"))
linkerSettings.append(.linkedFramework("SystemConfiguration"))
#endif

let package = Package(
    name: "xbuild",
    platforms: [.macOS(.v14)],
    products: [
        .executable(name: "xbuild", targets: ["xbuild"])
    ],
    targets: [
        .systemLibrary(name: "CXBuild", path: "Sources/CXBuild"),
        .executableTarget(
            name: "xbuild",
            dependencies: ["CXBuild"],
            path: "Sources/xbuild",
            linkerSettings: linkerSettings
        ),
    ]
)
