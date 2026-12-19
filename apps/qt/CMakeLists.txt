# AstroStudio for Windows, Linux (and later Android, iOS): Qt 6 Quick app over the C++ core (C API).
# Built from the top-level CMakeLists.txt when Qt 6 is found (ASTRO_BUILD_APP).
cmake_minimum_required(VERSION 3.21)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 Concurrent)
qt_standard_project_setup()
if(IOS)
    enable_language(OBJCXX)  # (src/FileAccessIos.mm)
endif()

qt_add_executable(AstroStudio WIN32 MACOSX_BUNDLE
    src/main.cpp
    src/I18n.h src/I18n.cpp
    src/CoreBridge.h src/CoreBridge.cpp
    src/ImageView.h src/ImageView.cpp
    src/ProcessingModel.h src/ProcessingModel.cpp src/Theme.h src/Theme.cpp src/AdjustModel.h src/AdjustModel.cpp src/PlanetaryModel.h src/PlanetaryModel.cpp
    src/Icon.h src/Icon.cpp src/ParamStore.h src/ParamStore.cpp
    src/Exif.h src/Exif.cpp src/TimelapseCore.h src/TimelapseCore.cpp src/TimelapseModel.h src/TimelapseModel.cpp
    src/VideoWriter.h src/VideoWriter.cpp
    src/Sites.h src/Sites.cpp src/MapService.h src/MapService.cpp src/Camera.h src/Camera.cpp src/LiveStackModel.h src/LiveStackModel.cpp
    src/PolarAlignModel.h src/PolarAlignModel.cpp
    src/FileAccess.h src/FileAccess.cpp
)

qt_add_qml_module(AstroStudio
    URI AstroStudioApp
    VERSION 1.0
    RESOURCE_PREFIX /qt/qml
    NO_RESOURCE_TARGET_PATH
    QML_FILES qml/Main.qml qml/ProcessingPage.qml qml/StepList.qml qml/ComponentPicker.qml qml/Inspector.qml
              qml/ParamEditor.qml qml/FileListEditor.qml qml/CurvesEditor.qml qml/PreviewPane.qml qml/FlowDialogs.qml
              qml/ComingSoon.qml qml/Section.qml qml/AdjustPage.qml qml/Histogram.qml qml/PlanetaryPage.qml qml/QualityGraph.qml
              qml/Segmented.qml qml/IconButton.qml qml/CurveDraw.js qml/LevelsEditor.qml qml/TransferCurve.qml
              qml/HistoryPanel.qml qml/FunctionPanel.qml qml/ToolRail.qml qml/ImageOverlays.qml qml/LayerMaskMenu.qml qml/SiteMap.qml
              qml/CompositeDialog.qml qml/ChannelDialog.qml
              qml/TimelapsePage.qml qml/TLFrameTable.qml qml/TLGraph.qml qml/TLPreview.qml
        qml/TLGroundOverlay.qml qml/TLRecipePanel.qml
              qml/TLDeflickerPanel.qml qml/TLTrailsPanel.qml qml/TLOutputPanel.qml qml/TLKeyframeDialog.qml
              qml/TLCopyDialog.qml qml/TLMaskDialog.qml qml/LabeledSlider.qml qml/WrapCheckBox.qml
              qml/LivePage.qml qml/LiveSettingsPanel.qml qml/LiveCameraPanel.qml qml/LiveMasterCapture.qml
              qml/LiveResultsPanel.qml qml/LiveDisplayPanel.qml qml/CameraControlRow.qml
              qml/PolarPage.qml qml/PolarImageArea.qml qml/PolarStepRow.qml qml/PolarRotatePanel.qml
              qml/PolarReticlePanel.qml qml/PolarDriftPanel.qml qml/SitePicker.qml qml/SitesDialog.qml
)

target_include_directories(AstroStudio PRIVATE src ${CMAKE_SOURCE_DIR}/Sources/AstroCore/include)
target_link_libraries(AstroStudio PRIVATE AstroCore Qt6::Core Qt6::Gui Qt6::Network Qt6::Qml Qt6::Quick Qt6::QuickControls2
                      Qt6::Concurrent)
if(WIN32)
    # time-lapse videos: Media Foundation (H.264 / HEVC encoders of Windows and the graphics card)
    target_link_libraries(AstroStudio PRIVATE mfplat mfreadwrite mfuuid ole32)
endif()
if(MSVC)
    target_compile_options(AstroStudio PRIVATE /utf-8 /MP${ASTRO_COMPILE_JOBS})
else()
    target_compile_options(AstroStudio PRIVATE -Wall -Wextra)
endif()

# Windows: the Qt DLLs and QML modules next to AstroStudio.exe after each build (windeployqt), so the app
# starts from Visual Studio (F5, "Open Folder" or the .sln) and from Explorer without setting PATH
if(WIN32)
    option(ASTRO_WINDEPLOYQT "Copy the Qt files next to AstroStudio.exe after building (windeployqt)" ON)
    get_target_property(_astro_qmake Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(_astro_qt_bin "${_astro_qmake}" DIRECTORY)
    find_program(ASTRO_WINDEPLOYQT_EXE windeployqt HINTS "${_astro_qt_bin}")
    if(ASTRO_WINDEPLOYQT AND ASTRO_WINDEPLOYQT_EXE)
        add_custom_command(TARGET AstroStudio POST_BUILD
            COMMAND "${ASTRO_WINDEPLOYQT_EXE}" $<IF:$<CONFIG:Debug>,--debug,--release> --qmldir
                    "${CMAKE_CURRENT_SOURCE_DIR}/qml" --no-translations --no-system-d3d-compiler --no-opengl-sw
                    --verbose 0 "$<TARGET_FILE:AstroStudio>"
            COMMENT "windeployqt: Qt files next to AstroStudio.exe")
    endif()
    set_property(DIRECTORY ${CMAKE_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT AstroStudio)

    # ZWO's ASI Camera SDK for Windows, unzipped into ThirdParty/ZWO (not in git): its 64-bit ASICamera2.dll is
    # copied next to AstroStudio.exe after each build, where the app loads it (the SDK is not needed to build)
    set(ASTRO_ZWO_SDK_DIR "${PROJECT_SOURCE_DIR}/ThirdParty/ZWO" CACHE PATH "ZWO ASI Camera SDK for Windows (unzipped)")
    file(GLOB_RECURSE _astro_asi_dlls CONFIGURE_DEPENDS "${ASTRO_ZWO_SDK_DIR}/ASICamera2.dll")
    list(FILTER _astro_asi_dlls INCLUDE REGEX "[/\\\\]x64[/\\\\]ASICamera2\\.dll$")
    if(_astro_asi_dlls)
        list(GET _astro_asi_dlls 0 _astro_asi_dll)
        message(STATUS "ZWO ASI SDK: ${_astro_asi_dll} (copied next to AstroStudio.exe)")
        add_custom_command(TARGET AstroStudio POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_astro_asi_dll}" "$<TARGET_FILE_DIR:AstroStudio>"
            COMMENT "ZWO ASI SDK: ASICamera2.dll next to AstroStudio.exe")
    else()
        message(STATUS "ZWO ASI SDK: not in ${ASTRO_ZWO_SDK_DIR} (ZWO cameras need ASICamera2.dll next to AstroStudio.exe)")
    endif()
endif()

# Android, iPhone / iPad (Qt for Android / iOS, configured with its qt-cmake): Image Processing and Image
# Adjustment first (the screens with cameras later)
if(ANDROID)
    set_target_properties(AstroStudio PROPERTIES
        QT_ANDROID_PACKAGE_NAME "io.github.fukute.astrostudio"
        QT_ANDROID_APP_NAME "AstroStudio"
        QT_ANDROID_TARGET_SDK_VERSION 35
        QT_ANDROID_VERSION_NAME "0.5.0"
        QT_ANDROID_VERSION_CODE 5)
elseif(IOS)
    set_target_properties(AstroStudio PROPERTIES
        MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.fukute.AstroStudio"
        MACOSX_BUNDLE_BUNDLE_NAME "AstroStudio"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "0.5.0"
        MACOSX_BUNDLE_BUNDLE_VERSION "5"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "io.github.fukute.AstroStudio"
        XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"  # iPhone, iPad
        # Qt's template with the app's folder in the Files app (Qt fills in the launch screen, CMake the names)
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/platform/ios/Info.plist.in")
    # "ファイルに保存" (the system's export picker)
    target_sources(AstroStudio PRIVATE src/FileAccessIos.mm)
    target_link_libraries(AstroStudio PRIVATE "-framework UIKit")
endif()

if(NOT ANDROID)
    install(TARGETS AstroStudio RUNTIME DESTINATION . BUNDLE DESTINATION .)
endif()
