cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

# StreamMulticast requires both frontend-api and Qt
option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" ON)
option(ENABLE_QT "Use Qt functionality" ON)

include(compilerconfig)
include(defaults)
include(helpers)

add_library(${CMAKE_PROJECT_NAME} MODULE)

# plugin-support static lib is auto-created by helpers_common.cmake from src/plugin-support.c.in
# It needs libobs include dirs so plugin-support.h's `#include <util/base.h>` resolves.

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

# Wire libobs include dirs into the auto-generated plugin-support helper target
if(TARGET plugin-support)
  target_link_libraries(plugin-support PRIVATE OBS::libobs)
endif()

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  find_package(Qt6 REQUIRED COMPONENTS Widgets Core Gui)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)

  # The obs-deps Qt6 ships with broken INTERFACE_INCLUDE_DIRECTORIES propagation
  # for some configurations. We hardcode the include search paths directly
  # to guarantee that <QtWidgets/QWidget> and <QWidget> both resolve.
  set(_OBSDEPS_QT6 "${CMAKE_CURRENT_SOURCE_DIR}/.deps/obs-deps-qt6-2025-07-11-x64")
  if(EXISTS "${_OBSDEPS_QT6}/include")
    target_include_directories(
      ${CMAKE_PROJECT_NAME}
      PRIVATE
        "${_OBSDEPS_QT6}/include"
        "${_OBSDEPS_QT6}/include/QtCore"
        "${_OBSDEPS_QT6}/include/QtGui"
        "${_OBSDEPS_QT6}/include/QtWidgets"
    )
  endif()

  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
endif()

# C++17 required
target_compile_features(${CMAKE_PROJECT_NAME} PRIVATE cxx_std_17)

# All source files (plugin-support.c is in its own static lib target,
# auto-created by helpers_common.cmake and linked via set_target_properties_plugin)
target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.cpp

    # Core layer
    src/core/Endpoint.cpp
    src/core/CanvasMigration.cpp
    src/core/CanvasResolve.cpp
    src/core/OwnedCanvasPolicy.cpp
    src/core/LayoutMath.cpp
    src/core/PreviewEdit.cpp
    src/core/ItemActions.cpp
    src/core/LockPolicy.cpp
    src/core/UndoStack.cpp
    src/core/MultiSelect.cpp
    src/core/BitrateYield.cpp
    src/core/BitrateSample.cpp
    src/core/SceneLink.cpp
    src/core/VerticalTransition.cpp
    src/core/CanvasScaleRef.cpp
    src/core/VerticalRecord.cpp
    src/core/ConfigStore.cpp
    src/core/EndpointRegistry.cpp
    src/core/LinkedStart.cpp
    src/core/ManualStart.cpp
    src/core/EndpointValidation.cpp
    src/core/MainServiceTarget.cpp
    src/core/ObsServiceImport.cpp
    src/core/ObsServiceMapping.cpp
    src/core/StreamlabsTikTok.cpp
    src/core/StreamlabsLogin.cpp
    src/core/AutosavePolicy.cpp
    src/core/AlertPolicy.cpp
    src/core/EncoderRecovery.cpp
    src/core/SafeZone.cpp

    # Pipeline layer
    src/pipeline/CanvasLookup.cpp
    src/pipeline/CanvasSceneNames.cpp
    src/pipeline/OwnedCanvas.cpp
    src/pipeline/VerticalRecorder.cpp
    src/pipeline/VerticalReplayBuffer.cpp
    src/pipeline/VerticalEncodeSession.cpp
    src/pipeline/EncoderFactory.cpp
    src/pipeline/OutputController.cpp
    src/pipeline/ControllerReaper.cpp
    src/pipeline/HealthSampler.cpp
    src/pipeline/Autosave.cpp
    src/pipeline/AlertMonitor.cpp
    src/pipeline/BitrateYieldDriver.cpp

    # UI layer
    src/ui/MultistreamDock.cpp
    src/ui/HealthTab.cpp
    src/ui/ConfigTab.cpp
    src/ui/EndpointDialog.cpp
    src/ui/CanvasPreview.cpp
    src/ui/VerticalCanvasDock.cpp
    src/ui/VerticalSceneList.cpp
    src/ui/VerticalSceneLink.cpp
    src/ui/ImportScenesDialog.cpp
    src/ui/VerticalItemList.cpp
    src/ui/TransformEditor.cpp
)

# Optional Streamlabs TikTok key provider (unofficial API, off by default).
# OFF: the plugin builds and behaves as before. The pure core above
# (StreamlabsTikTok.cpp, StreamlabsLogin.cpp, no network) is always compiled and unit-tested.
option(SMULTI_STREAMLABS_TIKTOK "Fetch the TikTok RTMP URL and key from Streamlabs at go-live (unofficial API)" OFF)
if(SMULTI_STREAMLABS_TIKTOK)
  target_sources(
    ${CMAKE_PROJECT_NAME}
    PRIVATE src/pipeline/StreamlabsTokenVault.cpp src/pipeline/StreamlabsClient.cpp src/pipeline/StreamlabsLoginFlow.cpp
  )
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE SMULTI_STREAMLABS_TIKTOK=1)
  # winhttp: API calls; crypt32: token vault (DPAPI); ws2_32 + bcrypt: browser login (loopback callback, PKCE)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE winhttp crypt32 ws2_32 bcrypt)
endif()

# winmm: PlaySoundW for the optional local alert sound (system DLL, no file shipped; Qt Multimedia is not used)
if(WIN32)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE winmm)
endif()

# Include directories
target_include_directories(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

# Install locale data
install(
  DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/data/locale"
  DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/obs-plugins/${CMAKE_PROJECT_NAME}"
)

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})

# Unit tests for pure logic (no OBS runtime). Off by default so the normal
# plugin build and CI are unchanged.
option(BUILD_TESTING "Build StreamMulticast unit tests" OFF)
if(BUILD_TESTING)
  enable_testing()
  add_subdirectory(tests)
endif()
