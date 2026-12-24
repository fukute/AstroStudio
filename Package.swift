// swift-tools-version:5.9
// AstroStudio - astrophotography processing app (macOS / SwiftUI + portable C++ core)
//
// Open this file with Xcode (File > Open... > Package.swift) and run the
// "AstroStudio" scheme. Camera RAW / DNG support needs LibRaw:
//     tools/build_libraw.sh   (or: brew install libraw)
// Without LibRaw the app still builds and handles FITS files.
//
// The Mac only. iPhone / iPad: AstroStudio.xcodeproj, scheme "AstroStudio iOS" (an app bundle, Info.plist, signing
// and the LibRaw of tools/build_libraw.sh --ios, none of which a package has). A package build for iOS stops at
// once with that message (Sources/AstroStudioApp/AstroStudioApp.swift) instead of linking the Mac's LibRaw.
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

// (the Mac's LibRaw: never for another platform, "Building for 'iOS', but linking … built for 'macOS'")
if let prefix = librawPrefix {
    coreCxxSettings += [
        .define("ASTRO_HAVE_LIBRAW", .when(platforms: [.macOS])),
        .unsafeFlags(["-I\(prefix)/include"], .when(platforms: [.macOS])),
    ]
    coreLinkerSettings += [
        .unsafeFlags(["-L\(prefix)/lib"], .when(platforms: [.macOS])),
        .linkedLibrary("raw_r", .when(platforms: [.macOS])),
    ]
}

let package = Package(
    name: "AstroStudio",
    // iOS only so that an iOS build of the package compiles the core and reaches the message above (the default,
    // iOS 12, has no std::filesystem); the iPhone / iPad app itself is the "AstroStudio iOS" target of the project
    platforms: [.macOS(.v13), .iOS(.v16)],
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
