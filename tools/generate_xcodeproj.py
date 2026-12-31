#!/usr/bin/env python3
"""Generates AstroStudio.xcodeproj from the files in Sources/ and Tests/.

Run again after adding or removing source files:
    python3 tools/generate_xcodeproj.py

Targets
  AstroStudio      macOS app (SwiftUI + C++ core, bridging header)
  AstroStudio iOS  the same app for iPhone / iPad (the same sources; for now without the screens of
                   time-lapse, Moon & planets, live stacking and polar alignment)
  core_tests       command line unit tests of the core
  stack_stress     large frame count test (arguments: N width height [workdir])
"""
import hashlib
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROJECT = os.path.join(ROOT, "AstroStudio.xcodeproj")

FILE_TYPES = {
    ".swift": "sourcecode.swift",
    ".cpp": "sourcecode.cpp.cpp",
    ".mm": "sourcecode.cpp.objcpp",
    ".inc": "sourcecode.cpp.h",
    ".hpp": "sourcecode.cpp.h",
    ".h": "sourcecode.c.h",
    ".xcconfig": "text.xcconfig",
    ".md": "net.daringfireball.markdown",
    ".txt": "text",
    ".py": "text.script.python",
    ".swiftpm": "text",
    ".xcassets": "folder.assetcatalog",
    ".xcprivacy": "text.xml",
}


def oid(*parts):
    return hashlib.md5("/".join(parts).encode("utf-8")).hexdigest()[:24].upper()


def q(v):
    if isinstance(v, (list, tuple)):
        return "(" + "".join(q(x) + ", " for x in v) + ")"
    s = str(v)
    if s and re.fullmatch(r"[A-Za-z0-9_$/.]+", s) and not s.startswith("$("):
        return s
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def files_under(rel, exts):
    out = []
    base = os.path.join(ROOT, rel)
    for d, _, names in os.walk(base):
        for n in names:
            if os.path.splitext(n)[1] in exts:
                out.append(os.path.relpath(os.path.join(d, n), ROOT).replace(os.sep, "/"))
    return sorted(out)


core_sources = files_under("Sources/AstroCore", {".cpp", ".mm"})
core_headers = files_under("Sources/AstroCore", {".hpp", ".h", ".inc"})
app_sources = files_under("Sources/AstroStudioApp", {".swift"})
# iPhone / iPad: the same sources (the screens of all the Mac's windows; Platform.swift for what differs)
ios_app_sources = list(app_sources)
extra = ["Config/AstroStudio.xcconfig", "Config/AstroStudio-Bridging-Header.h", "README.md",
         "CMakeLists.txt", "Package.swift", "tools/generate_xcodeproj.py"]
extra = [e for e in extra if os.path.exists(os.path.join(ROOT, e))]
test_sources = {"core_tests": "Tests/CoreTests/core_tests.cpp", "stack_stress": "Tests/CoreTests/stack_stress.cpp"}
# the app icon (tools/icon/make_icons.py) for both apps
app_resources = [r for r in ["Resources/AstroStudio.xcassets", "Resources/PrivacyInfo.xcprivacy"] if os.path.exists(os.path.join(ROOT, r))]
test_headers = files_under("Tests/CoreTests", {".hpp"})

objects = {}  # id -> (section, comment, dict)


def add(section, ident, comment, body):
    objects[ident] = (section, comment, body)
    return ident


# ---------------------------------------------------------------- file references
file_refs = {}
for path in core_sources + core_headers + app_sources + extra + list(test_sources.values()) + test_headers + app_resources:
    ext = os.path.splitext(path)[1] if not path.endswith("Package.swift") else ".swift"
    ftype = "text" if path.endswith("CMakeLists.txt") else FILE_TYPES.get(ext, "text")
    name = os.path.basename(path)
    file_refs[path] = add("PBXFileReference", oid("ref", path), name, {
        "isa": "PBXFileReference", "lastKnownFileType": ftype, "name": name, "path": path,
        "sourceTree": "SOURCE_ROOT"})

products = {
    "AstroStudio": add("PBXFileReference", oid("product", "AstroStudio"), "AstroStudio.app", {
        "isa": "PBXFileReference", "explicitFileType": "wrapper.application", "includeInIndex": 0,
        "path": "AstroStudio.app", "sourceTree": "BUILT_PRODUCTS_DIR"}),
    "AstroStudio iOS": add("PBXFileReference", oid("product", "AstroStudio iOS"), "AstroStudio.app", {
        "isa": "PBXFileReference", "explicitFileType": "wrapper.application", "includeInIndex": 0,
        "path": "AstroStudio.app", "sourceTree": "BUILT_PRODUCTS_DIR"}),
}
for t in test_sources:
    products[t] = add("PBXFileReference", oid("product", t), t, {
        "isa": "PBXFileReference", "explicitFileType": "compiled.mach-o.executable", "includeInIndex": 0,
        "path": t, "sourceTree": "BUILT_PRODUCTS_DIR"})


# ---------------------------------------------------------------- groups
def group(name, children, key):
    return add("PBXGroup", oid("group", key), name, {
        "isa": "PBXGroup", "children": children, "name": name, "sourceTree": "<group>"})


def tree_group(name, paths, prefix, key):
    """Nested groups mirroring folders below `prefix`."""
    sub = {}
    direct = []
    for p in paths:
        rest = p[len(prefix):].lstrip("/")
        if "/" in rest:
            sub.setdefault(rest.split("/")[0], []).append(p)
        else:
            direct.append(p)
    children = [group_id for group_id in
                (tree_group(d, sub[d], prefix + "/" + d, key + "/" + d) for d in sorted(sub))]
    children += [file_refs[p] for p in sorted(direct)]
    return group(name, children, key)


g_app = tree_group("AstroStudioApp", app_sources, "Sources/AstroStudioApp", "app")
g_core = tree_group("AstroCore", core_sources + core_headers, "Sources/AstroCore", "core")
g_tests = group("Tests", [file_refs[p] for p in list(test_sources.values()) + test_headers], "tests")
g_config = group("Config", [file_refs[p] for p in extra], "config")
g_resources = group("Resources", [file_refs[p] for p in app_resources], "resources")
g_products = group("Products", list(products.values()), "products")
main_group = add("PBXGroup", oid("group", "main"), "", {
    "isa": "PBXGroup", "children": [g_app, g_core, g_tests, g_config, g_resources, g_products], "sourceTree": "<group>"})


# ---------------------------------------------------------------- build settings
xcconfig = file_refs["Config/AstroStudio.xcconfig"]
header_paths = ["$(inherited)", "$(SRCROOT)/Sources/AstroCore", "$(SRCROOT)/Sources/AstroCore/include",
                "$(ASTRO_LIBRAW_HEADER_PATHS)"]
common = {
    "ALWAYS_SEARCH_USER_PATHS": "NO",
    "CLANG_CXX_LANGUAGE_STANDARD": "c++17",
    "CLANG_CXX_LIBRARY": "libc++",
    "CLANG_ENABLE_MODULES": "YES",
    "CLANG_ENABLE_OBJC_ARC": "YES",
    "GCC_C_LANGUAGE_STANDARD": "gnu11",
    "HEADER_SEARCH_PATHS": header_paths,
    "LIBRARY_SEARCH_PATHS": ["$(inherited)", "$(ASTRO_LIBRAW_LIBRARY_PATHS)"],
    "OTHER_LDFLAGS": ["$(inherited)", "$(ASTRO_LIBRAW_LDFLAGS)", "$(ASTRO_ZLIB_LDFLAGS)", "$(ASTRO_METAL_LDFLAGS)"],
    "MACOSX_DEPLOYMENT_TARGET": "12.0",
    # ASTRO_ARCHS (Config/AstroStudio.xcconfig): this Mac's architecture by default, Release too, because
    # Homebrew's LibRaw is arm64 only on Apple silicon (x86_64 only on an Intel Mac); "arm64 x86_64" for
    # Apple silicon + Intel with the universal LibRaw of tools/build_libraw.sh
    "ARCHS": "$(ASTRO_ARCHS)",
    "ONLY_ACTIVE_ARCH": "YES",
    "SDKROOT": "macosx",
    "SWIFT_VERSION": "5.0",
    "CODE_SIGN_IDENTITY": "-",
    "CODE_SIGN_STYLE": "Manual",
    "ENABLE_HARDENED_RUNTIME": "NO",
}
debug = dict(common, **{
    "DEBUG_INFORMATION_FORMAT": "dwarf",
    "ENABLE_TESTABILITY": "YES",
    "GCC_DYNAMIC_NO_PIC": "NO",
    # image processing is far too slow without optimization; C++ is optimized even in Debug
    "GCC_OPTIMIZATION_LEVEL": "2",
    "GCC_PREPROCESSOR_DEFINITIONS": ["DEBUG=1", "$(inherited)", "$(ASTRO_LIBRAW_DEFINES)", "$(ASTRO_ZLIB_DEFINES)", "$(ASTRO_METAL_DEFINES)"],
    "ONLY_ACTIVE_ARCH": "YES",
    "SWIFT_ACTIVE_COMPILATION_CONDITIONS": "DEBUG",
    "SWIFT_OPTIMIZATION_LEVEL": "-Onone",
})
release = dict(common, **{
    "DEBUG_INFORMATION_FORMAT": "dwarf-with-dsym",
    "ONLY_ACTIVE_ARCH": "NO",  # every architecture of ASTRO_ARCHS
    "ENABLE_NS_ASSERTIONS": "NO",
    "GCC_OPTIMIZATION_LEVEL": "3",
    "GCC_PREPROCESSOR_DEFINITIONS": ["NDEBUG=1", "$(inherited)", "$(ASTRO_LIBRAW_DEFINES)", "$(ASTRO_ZLIB_DEFINES)", "$(ASTRO_METAL_DEFINES)"],
    "SWIFT_COMPILATION_MODE": "wholemodule",
    "SWIFT_OPTIMIZATION_LEVEL": "-O",
})


def config_list(key, settings_by_name, base=None):
    ids = []
    for name, settings in settings_by_name:
        body = {"isa": "XCBuildConfiguration", "buildSettings": settings, "name": name}
        if base:
            body["baseConfigurationReference"] = base
        ids.append(add("XCBuildConfiguration", oid("config", key, name), name, body))
    return add("XCConfigurationList", oid("configlist", key), "Build configuration list for " + key, {
        "isa": "XCConfigurationList", "buildConfigurations": ids, "defaultConfigurationIsVisible": 0,
        "defaultConfigurationName": "Release"})


project_configs = config_list("project", [("Debug", debug), ("Release", release)], base=xcconfig)

app_settings = {
    "PRODUCT_NAME": "$(TARGET_NAME)",
    # Mac only: without this, Xcode 27 also offers iPhone as a destination of the scheme "AstroStudio"
    # (iPhone / iPad: the target "AstroStudio iOS")
    "SDKROOT": "macosx",
    "SUPPORTED_PLATFORMS": "macosx",
    "SUPPORTS_MACCATALYST": "NO",
    "PRODUCT_BUNDLE_IDENTIFIER": "com.example.AstroStudio",
    "MARKETING_VERSION": "0.5.6",
    "CURRENT_PROJECT_VERSION": "1",
    "GENERATE_INFOPLIST_FILE": "YES",
    "INFOPLIST_KEY_CFBundleDisplayName": "AstroStudio",
    "INFOPLIST_KEY_LSApplicationCategoryType": "public.app-category.photography",
    "ASSETCATALOG_COMPILER_APPICON_NAME": "AppIcon",
    "INFOPLIST_KEY_NSHumanReadableCopyright": "Copyright © 2026 Junkski. MIT License.",
    "COMBINE_HIDPI_IMAGES": "YES",
    "ENABLE_APP_SANDBOX": "NO",
    # libusb for ZWO's SDK (loaded at run time; it asks for @rpath/libusb-1.0.0.dylib): Homebrew's
    "LD_RUNPATH_SEARCH_PATHS": ["$(inherited)", "@executable_path/../Frameworks", "/opt/homebrew/lib", "/usr/local/lib"],
    "SWIFT_OBJC_BRIDGING_HEADER": "Config/AstroStudio-Bridging-Header.h",
    "SWIFT_EMIT_LOC_STRINGS": "NO",
}
# iPhone / iPad: everything that the project sets for the Mac is set again here
ios_common = {
    "PRODUCT_NAME": "AstroStudio",
    "PRODUCT_BUNDLE_IDENTIFIER": "$(ASTRO_IOS_BUNDLE_ID)",
    "MARKETING_VERSION": "0.5.6",
    "CURRENT_PROJECT_VERSION": "11",
    "SDKROOT": "iphoneos",
    "SUPPORTED_PLATFORMS": "iphoneos iphonesimulator",
    "SUPPORTS_MACCATALYST": "NO",
    "TARGETED_DEVICE_FAMILY": "1,2",
    "IPHONEOS_DEPLOYMENT_TARGET": "16.0",
    "ARCHS": "$(ARCHS_STANDARD)",
    "CODE_SIGN_STYLE": "Automatic",
    "CODE_SIGN_IDENTITY": "Apple Development",
    "DEVELOPMENT_TEAM": "$(ASTRO_IOS_TEAM)",
    "ENABLE_HARDENED_RUNTIME": "NO",
    "GENERATE_INFOPLIST_FILE": "YES",
    "INFOPLIST_KEY_CFBundleDisplayName": "AstroStudio",
    "INFOPLIST_KEY_NSHumanReadableCopyright": "Copyright © 2026 Junkski. MIT License.",
    "INFOPLIST_KEY_UIApplicationSceneManifest_Generation": "YES",
    "ASSETCATALOG_COMPILER_APPICON_NAME": "AppIcon",
    "INFOPLIST_KEY_UIApplicationSupportsIndirectInputEvents": "YES",
    "INFOPLIST_KEY_UILaunchScreen_Generation": "YES",
    # INDI servers (a Raspberry Pi with the cameras) on the local network; videos of a time-lapse into Photos
    "INFOPLIST_KEY_NSLocalNetworkUsageDescription":
        "ライブスタック・極軸合わせで、INDI・ASCOM Alpaca のサーバー（Raspberry Pi や PC につないだカメラ）に Wi-Fi でつなぎます。",
    "INFOPLIST_KEY_NSPhotoLibraryUsageDescription":
        "iCloud 写真にある RAW の元のファイルを読み込みます (reads the original RAW files kept in iCloud Photos)",
    "INFOPLIST_KEY_NSPhotoLibraryAddUsageDescription":
        "書き出したタイムラプスの動画や、重ねた画像を「写真」に保存します。",
    # the app's folder in the Files app (このiPhone内 → AstroStudio): results, saved files
    "INFOPLIST_KEY_UIFileSharingEnabled": "YES",
    "INFOPLIST_KEY_LSSupportsOpeningDocumentsInPlace": "YES",
    "INFOPLIST_KEY_UISupportedInterfaceOrientations_iPhone":
        "UIInterfaceOrientationPortrait UIInterfaceOrientationLandscapeLeft UIInterfaceOrientationLandscapeRight",
    "INFOPLIST_KEY_UISupportedInterfaceOrientations_iPad":
        "UIInterfaceOrientationPortrait UIInterfaceOrientationPortraitUpsideDown UIInterfaceOrientationLandscapeLeft "
        "UIInterfaceOrientationLandscapeRight",
    "HEADER_SEARCH_PATHS": ["$(SRCROOT)/Sources/AstroCore", "$(SRCROOT)/Sources/AstroCore/include",
                            "$(SRCROOT)/ThirdParty/LibRaw-iOS/include"],
    # LibRaw of tools/build_libraw.sh --ios: one for the devices, one for the simulator; linked by its full path
    # (ASTRO_IOS_LIBRAW_LDFLAGS), so that no other libraw_r.a (the Mac's in ThirdParty/LibRaw) can be taken
    "LIBRARY_SEARCH_PATHS": ["$(SRCROOT)/ThirdParty/LibRaw-iOS/$(PLATFORM_NAME)/lib"],
    "OTHER_LDFLAGS": ["$(ASTRO_IOS_LIBRAW_LDFLAGS)", "$(ASTRO_ZLIB_LDFLAGS)", "$(ASTRO_METAL_LDFLAGS)"],
    "LD_RUNPATH_SEARCH_PATHS": ["$(inherited)", "@executable_path/Frameworks"],
    "SWIFT_OBJC_BRIDGING_HEADER": "Config/AstroStudio-Bridging-Header.h",
    "SWIFT_EMIT_LOC_STRINGS": "NO",
    # the LibRaw check (tools/check_ios_libraw.sh) reads ThirdParty/LibRaw-iOS
    "ENABLE_USER_SCRIPT_SANDBOXING": "NO",
}
ios_defines = ["$(ASTRO_IOS_LIBRAW_DEFINES)", "$(ASTRO_ZLIB_DEFINES)", "$(ASTRO_METAL_DEFINES)"]
ios_debug = dict(ios_common, **{"ONLY_ACTIVE_ARCH": "YES", "GCC_PREPROCESSOR_DEFINITIONS": ["DEBUG=1"] + ios_defines})
ios_release = dict(ios_common, **{"ONLY_ACTIVE_ARCH": "NO", "GCC_PREPROCESSOR_DEFINITIONS": ["NDEBUG=1"] + ios_defines})

tool_settings = {
    "PRODUCT_NAME": "$(TARGET_NAME)",
    "HEADER_SEARCH_PATHS": header_paths + ["$(SRCROOT)/Tests/CoreTests"],
}


# ---------------------------------------------------------------- targets
def target(name, sources, product_type, settings, release_settings=None, check_script=None, resources=()):
    build_files = []
    for p in sources:
        build_files.append(add("PBXBuildFile", oid("build", name, p), os.path.basename(p) + " in Sources", {
            "isa": "PBXBuildFile", "fileRef": file_refs[p]}))
    src_phase = add("PBXSourcesBuildPhase", oid("phase", name, "sources"), "Sources", {
        "isa": "PBXSourcesBuildPhase", "buildActionMask": 2147483647, "files": build_files,
        "runOnlyForDeploymentPostprocessing": 0})
    fw_phase = add("PBXFrameworksBuildPhase", oid("phase", name, "frameworks"), "Frameworks", {
        "isa": "PBXFrameworksBuildPhase", "buildActionMask": 2147483647, "files": [],
        "runOnlyForDeploymentPostprocessing": 0})
    phases = [src_phase, fw_phase]
    if check_script:
        # a script before the sources (a check with a clear message instead of a later compiler / linker error)
        phases.insert(0, add("PBXShellScriptBuildPhase", oid("phase", name, "check"), check_script[0], {
            "isa": "PBXShellScriptBuildPhase", "alwaysOutOfDate": 1, "buildActionMask": 2147483647, "files": [],
            "inputFileListPaths": [], "inputPaths": [], "name": check_script[0], "outputFileListPaths": [],
            "outputPaths": [], "runOnlyForDeploymentPostprocessing": 0, "shellPath": "/bin/sh",
            "shellScript": check_script[1]}))
    if product_type.endswith("application"):
        res_files = [add("PBXBuildFile", oid("build", name, p), os.path.basename(p) + " in Resources", {
            "isa": "PBXBuildFile", "fileRef": file_refs[p]}) for p in resources]
        phases.append(add("PBXResourcesBuildPhase", oid("phase", name, "resources"), "Resources", {
            "isa": "PBXResourcesBuildPhase", "buildActionMask": 2147483647, "files": res_files,
            "runOnlyForDeploymentPostprocessing": 0}))
    clist = config_list(name, [("Debug", dict(settings)), ("Release", dict(release_settings or settings))])
    return add("PBXNativeTarget", oid("target", name), name, {
        "isa": "PBXNativeTarget", "buildConfigurationList": clist, "buildPhases": phases,
        "buildRules": [], "dependencies": [], "name": name, "productName": name,
        "productReference": products[name], "productType": product_type})


targets = [target("AstroStudio", app_sources + core_sources, "com.apple.product-type.application", app_settings,
                  resources=app_resources),
           target("AstroStudio iOS", ios_app_sources + core_sources, "com.apple.product-type.application",
                  ios_debug, ios_release,
                  check_script=("Check LibRaw (iPhone / iPad)", '"$SRCROOT/tools/check_ios_libraw.sh"'),
                  resources=app_resources)]
for t, src in test_sources.items():
    targets.append(target(t, [src] + core_sources, "com.apple.product-type.tool", tool_settings))

root = add("PBXProject", oid("project"), "Project object", {
    "isa": "PBXProject",
    "attributes": {"BuildIndependentTargetsInParallel": 1, "LastSwiftUpdateCheck": 1500, "LastUpgradeCheck": 1500,
                   "TargetAttributes": {t: {"CreatedOnToolsVersion": "15.0"} for t in targets}},
    "buildConfigurationList": project_configs,
    "compatibilityVersion": "Xcode 14.0",
    "developmentRegion": "ja",
    "hasScannedForEncodings": 0,
    "knownRegions": ["ja", "en", "Base"],
    "mainGroup": main_group,
    "productRefGroup": g_products,
    "projectDirPath": "",
    "projectRoot": "",
    "targets": targets,
})


# ---------------------------------------------------------------- write
def comment_of(v):
    return objects[v][1] if isinstance(v, str) and v in objects else None


def fmt_value(v, indent):
    pad = "\t" * indent
    if isinstance(v, dict):
        lines = ["{"]
        for k in sorted(v, key=lambda k: (k != "isa", k)):
            lines.append(pad + "\t" + q(k) + " = " + fmt_value(v[k], indent + 1) + ";")
        lines.append(pad + "}")
        return "\n".join(lines)
    if isinstance(v, (list, tuple)):
        if not v:
            return "(\n" + pad + ")"
        lines = ["("]
        for x in v:
            c = comment_of(x)
            lines.append(pad + "\t" + q(x) + (" /* " + c + " */" if c else "") + ",")
        lines.append(pad + ")")
        return "\n".join(lines)
    c = comment_of(v)
    return q(v) + (" /* " + c + " */" if c else "")


out = ["// !$*UTF8*$!", "{", "\tarchiveVersion = 1;", "\tclasses = {", "\t};", "\tobjectVersion = 56;", "\tobjects = {"]
for section in ["PBXBuildFile", "PBXFileReference", "PBXFrameworksBuildPhase", "PBXGroup", "PBXNativeTarget",
                "PBXProject", "PBXResourcesBuildPhase", "PBXShellScriptBuildPhase", "PBXSourcesBuildPhase",
                "XCBuildConfiguration",
                "XCConfigurationList"]:
    items = sorted((k, v) for k, v in objects.items() if v[0] == section)
    if not items:
        continue
    out.append("")
    out.append("/* Begin %s section */" % section)
    for ident, (_, comment, body) in items:
        out.append("\t\t%s%s = %s;" % (ident, " /* %s */" % comment if comment else "", fmt_value(body, 2)))
    out.append("/* End %s section */" % section)
out += ["\t};", "\trootObject = %s /* Project object */;" % root, "}", ""]

os.makedirs(os.path.join(PROJECT, "project.xcworkspace"), exist_ok=True)
with open(os.path.join(PROJECT, "project.pbxproj"), "w", encoding="utf-8") as f:
    f.write("\n".join(out))
with open(os.path.join(PROJECT, "project.xcworkspace", "contents.xcworkspacedata"), "w", encoding="utf-8") as f:
    f.write('<?xml version="1.0" encoding="UTF-8"?>\n<Workspace\n   version = "1.0">\n'
            '   <FileRef\n      location = "self:">\n   </FileRef>\n</Workspace>\n')

# shared schemes for the apps (so ⌘R runs the app, not a test tool)
scheme_dir = os.path.join(PROJECT, "xcshareddata", "xcschemes")
os.makedirs(scheme_dir, exist_ok=True)
for app_target, blueprint in [(targets[0], "AstroStudio"), (targets[1], "AstroStudio iOS")]:
    # in Xcode's own layout (one attribute a line): otherwise Xcode rewrites the file when it opens the
    # project, and the changed file stops git pull
    def ref(indent):
        p = " " * indent
        return (f'{p}<BuildableReference\n'
                f'{p}   BuildableIdentifier = "primary"\n'
                f'{p}   BlueprintIdentifier = "{app_target}"\n'
                f'{p}   BuildableName = "AstroStudio.app"\n'
                f'{p}   BlueprintName = "{blueprint}"\n'
                f'{p}   ReferencedContainer = "container:AstroStudio.xcodeproj">\n'
                f'{p}</BuildableReference>')
    scheme = f'''<?xml version="1.0" encoding="UTF-8"?>
<Scheme
   LastUpgradeVersion = "1500"
   version = "1.3">
   <BuildAction
      parallelizeBuildables = "YES"
      buildImplicitDependencies = "YES">
      <BuildActionEntries>
         <BuildActionEntry
            buildForTesting = "YES"
            buildForRunning = "YES"
            buildForProfiling = "YES"
            buildForArchiving = "YES"
            buildForAnalyzing = "YES">
{ref(12)}
         </BuildActionEntry>
      </BuildActionEntries>
   </BuildAction>
   <TestAction
      buildConfiguration = "Debug"
      selectedDebuggerIdentifier = "Xcode.DebuggerFoundation.Debugger.LLDB"
      selectedLauncherIdentifier = "Xcode.DebuggerFoundation.Launcher.LLDB"
      shouldUseLaunchSchemeArgsEnv = "YES">
      <Testables>
      </Testables>
   </TestAction>
   <LaunchAction
      buildConfiguration = "Debug"
      selectedDebuggerIdentifier = "Xcode.DebuggerFoundation.Debugger.LLDB"
      selectedLauncherIdentifier = "Xcode.DebuggerFoundation.Launcher.LLDB"
      launchStyle = "0"
      useCustomWorkingDirectory = "NO"
      ignoresPersistentStateOnLaunch = "NO"
      debugDocumentVersioning = "YES"
      debugServiceExtension = "internal"
      allowLocationSimulation = "YES">
      <BuildableProductRunnable
         runnableDebuggingMode = "0">
{ref(9)}
      </BuildableProductRunnable>
   </LaunchAction>
   <ProfileAction
      buildConfiguration = "Release"
      shouldUseLaunchSchemeArgsEnv = "YES"
      savedToolIdentifier = ""
      useCustomWorkingDirectory = "NO"
      debugDocumentVersioning = "YES">
      <BuildableProductRunnable
         runnableDebuggingMode = "0">
{ref(9)}
      </BuildableProductRunnable>
   </ProfileAction>
   <AnalyzeAction
      buildConfiguration = "Debug">
   </AnalyzeAction>
   <ArchiveAction
      buildConfiguration = "Release"
      revealArchiveInOrganizer = "YES">
   </ArchiveAction>
</Scheme>
'''
    with open(os.path.join(scheme_dir, blueprint + ".xcscheme"), "w", encoding="utf-8") as f:
        f.write(scheme)

print("wrote", PROJECT)
print("  app sources:", len(app_sources), "(iOS", len(ios_app_sources), ")  core sources:", len(core_sources),
      " targets:", len(targets))
