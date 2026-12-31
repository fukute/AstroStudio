# AstroStudio for Windows, Linux (and later Android, iOS): Qt 6 Quick app over the C++ core (C API).
# Built from the top-level CMakeLists.txt when Qt 6 is found (ASTRO_BUILD_APP).
cmake_minimum_required(VERSION 3.21)

find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickControls2 Concurrent)
qt_standard_project_setup()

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
    src/FileAccess.h src/FileAccess.cpp src/AndroidDocuments.h src/AndroidDocuments.cpp
)

qt_add_qml_module(AstroStudio
    URI AstroStudioApp
    VERSION 1.0
    RESOURCE_PREFIX /qt/qml
    NO_RESOURCE_TARGET_PATH
    QML_FILES qml/Main.qml qml/AdaptivePanes.qml qml/ScrollRow.qml qml/ZoomBar.qml qml/OpenDialog.qml qml/ProcessingPage.qml qml/StepList.qml qml/ComponentPicker.qml qml/Inspector.qml
              qml/ParamEditor.qml qml/FileListEditor.qml qml/CurvesEditor.qml qml/PreviewPane.qml qml/FlowDialogs.qml
              qml/ComingSoon.qml qml/Section.qml qml/AdjustPage.qml qml/Histogram.qml qml/PlanetaryPage.qml qml/QualityGraph.qml
              qml/Segmented.qml qml/IconButton.qml qml/CurveDraw.js qml/CropMath.js qml/CropDial.qml qml/LevelsEditor.qml qml/TransferCurve.qml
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

# the look of the controls (the Qt Quick Controls style "AstroStyle", set in main.cpp)
file(GLOB _astro_style CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/style/AstroStyle/*.qml")
qt_add_resources(AstroStudio "astrostyle" PREFIX "/qt/qml" BASE style FILES style/AstroStyle/qmldir ${_astro_style})

# the app icon (tools/icon/make_icons.py): the window icon, AstroStudio.exe's icon, Android's launcher icon
qt_add_resources(AstroStudio "appicon"
    PREFIX "/icons"
    BASE resources/icons
    FILES resources/icons/astrostudio-16.png resources/icons/astrostudio-24.png resources/icons/astrostudio-32.png
          resources/icons/astrostudio-48.png resources/icons/astrostudio-64.png resources/icons/astrostudio-128.png
          resources/icons/astrostudio-256.png resources/icons/astrostudio-512.png)
if(WIN32)
    target_sources(AstroStudio PRIVATE resources/AstroStudio.rc)
endif()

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

    # The camera makers' SDKs for Windows, unzipped into ThirdParty/ZWO and ThirdParty/PlayerOne (not in git): their
    # 64-bit DLL is copied next to AstroStudio.exe after each build, where the app loads it (not needed to build)
    function(astro_camera_sdk title folder dll)
        file(GLOB_RECURSE found CONFIGURE_DEPENDS "${folder}/${dll}")
        string(REPLACE "." "\\." pattern "${dll}")
        list(FILTER found INCLUDE REGEX "[/\\]x64[/\\]${pattern}$")
        if(found)
            list(GET found 0 file)
            message(STATUS "${title}: ${file} (copied next to AstroStudio.exe)")
            add_custom_command(TARGET AstroStudio POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${file}" "$<TARGET_FILE_DIR:AstroStudio>"
                COMMENT "${title}: ${dll} next to AstroStudio.exe")
        else()
            message(STATUS "${title}: not in ${folder} (its cameras need ${dll} next to AstroStudio.exe)")
        endif()
    endfunction()
    set(ASTRO_ZWO_SDK_DIR "${PROJECT_SOURCE_DIR}/ThirdParty/ZWO" CACHE PATH "ZWO ASI Camera SDK for Windows (unzipped)")
    set(ASTRO_PLAYERONE_SDK_DIR "${PROJECT_SOURCE_DIR}/ThirdParty/PlayerOne" CACHE PATH "Player One Camera SDK for Windows (unzipped)")
    # QHY (PoleMaster too), SVBONY, ToupTek and its brands: the DLLs of the x64 folders in ThirdParty/CameraSDKs
    set(ASTRO_CAMERA_SDKS_DIR "${PROJECT_SOURCE_DIR}/ThirdParty/CameraSDKs" CACHE PATH "Other camera SDKs for Windows (unzipped)")
    file(GLOB_RECURSE _dlls CONFIGURE_DEPENDS "${ASTRO_CAMERA_SDKS_DIR}/*.dll")
    list(FILTER _dlls INCLUDE REGEX "/[xX]64/[^/]*$")
    foreach(_dll IN LISTS _dlls)
        message(STATUS "Camera SDK: ${_dll} (copied next to AstroStudio.exe)")
        add_custom_command(TARGET AstroStudio POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:AstroStudio>")
    endforeach()
    astro_camera_sdk("ZWO ASI SDK" "${ASTRO_ZWO_SDK_DIR}" ASICamera2.dll)
    astro_camera_sdk("Player One SDK" "${ASTRO_PLAYERONE_SDK_DIR}" PlayerOneCamera.dll)
endif()

# Android, iPhone / iPad (Qt for Android / iOS, configured with its qt-cmake): the same screens
# as on computers (cameras: INDI servers)
if(ANDROID)
    set_target_properties(AstroStudio PROPERTIES
        QT_ANDROID_PACKAGE_NAME "io.github.fukute.astrostudio"
        QT_ANDROID_APP_NAME "AstroStudio"
        QT_ANDROID_TARGET_SDK_VERSION 35
        QT_ANDROID_VERSION_NAME "0.5.7"
        QT_ANDROID_VERSION_CODE 13
        # the launcher icon: android/res (an adaptive icon and the older one). Qt before 6.9 ignores the name, the package
        # and the icon set here: android/AndroidManifest.xml has them
        QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android"
        QT_ANDROID_APP_ICON "@mipmap/ic_launcher")
    target_link_libraries(AstroStudio PRIVATE mediandk)  # the video of the time-lapse (VideoWriter.cpp)
    # the result of the system's file picker (AndroidDocuments.cpp: qandroidextras_p.h)
    if(NOT TARGET Qt6::CorePrivate)
        find_package(Qt6 QUIET COMPONENTS CorePrivate)  # (Qt 6.10 and later: a package of its own)
    endif()
    target_link_libraries(AstroStudio PRIVATE Qt6::CorePrivate)
endif()

if(NOT ANDROID)
    install(TARGETS AstroStudio RUNTIME DESTINATION . BUNDLE DESTINATION .)
endif()
