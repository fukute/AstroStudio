// swift-tools-version:5.9
// AstroStudio - astrophotography processing app (macOS / SwiftUI + portable C++ core)
//
// Open this file with Xcode (File > Open... > Package.swift) and run the
// "AstroStudio" scheme. Camera RAW / DNG support needs LibRaw:
//     tools/build_libraw.sh   (or: brew install libraw)
// Without LibRaw the app still builds and handles FITS files.
import Foundation
import PackageDescription

// LibRaw built by tools/build_libraw.sh (ThirdParty/LibRaw, universal static library) or
// Homebrew (Apple Silicon: /opt/homebrew, Intel: /usr/local)
let librawPrefix: String? = ["\(Context.packageDirectory)/ThirdParty/LibRaw", "/opt/homebrew", "/usr/local"].first {
    FileManager.default.fileExists(atPath: "\($0)/include/libraw/libraw.h")
}

var coreCxxSettings: [CXXSetting] = [
    .headerSearchPath("."),
    // image processing is unusably slow at -Onone
    .unsafeFlags(["-O2"], .when(configuration: .debug)),
]
var coreLinkerSettings: [LinkerSetting] = []

// zlib (ZIP compressed TIFF) is part of macOS
coreCxxSettings.append(.define("ASTRO_HAVE_ZLIB"))
coreLinkerSettings.append(.linkedLibrary("z"))

// GPU (Metal): gpu/GpuMetal.mm (Objective-C++); without it the core uses the CPU only
coreCxxSettings.append(.define("ASTRO_HAVE_METAL"))
coreLinkerSettings += [.linkedFramework("Metal"), .linkedFramework("Foundation")]

if let prefix = librawPrefix {
    coreCxxSettings += [
        .define("ASTRO_HAVE_LIBRAW"),
        .unsafeFlags(["-I\(prefix)/include"]),
    ]
    coreLinkerSettings += [
        .unsafeFlags(["-L\(prefix)/lib"]),
        .linkedLibrary("raw_r"),
    ]
}

let package = Package(
    name: "AstroStudio",
    platforms: [.macOS(.v13)],
    products: [
        .executable(name: "AstroStudio", targets: ["AstroStudioApp"]),
    ],
    targets: [
        // Portable C++17 processing core with a C API (include/AstroCore.h).
        // The same sources are built with CMake for Windows / Visual Studio.
        .target(
            name: "AstroCore",
            path: "Sources/AstroCore",
            publicHeadersPath: "include",
            cxxSettings: coreCxxSettings,
            linkerSettings: coreLinkerSettings
        ),
        // SwiftUI front end (macOS only)
        .executableTarget(
            name: "AstroStudioApp",
            dependencies: ["AstroCore"],
            path: "Sources/AstroStudioApp"
        ),
    ],
    cxxLanguageStandard: .cxx17
)
