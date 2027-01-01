cmake_minimum_required(VERSION 3.20)
project(djfila_studio VERSION 0.7.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Authoritative shared native C++20 Professional Audio Engine
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../native ${CMAKE_CURRENT_BINARY_DIR}/native_core)

set(CMAKE_AUTOMOC ON)

set(PHANTOM_QT_COMPONENTS
  Core
  Gui
  Qml
  Quick
  QuickControls2
  Multimedia
  Network
)
if(NOT ANDROID)
  list(APPEND PHANTOM_QT_COMPONENTS Test)
endif()
find_package(Qt6 6.8 REQUIRED COMPONENTS ${PHANTOM_QT_COMPONENTS})

qt_standard_project_setup(REQUIRES 6.8)

# Assemble a clean QML runtime directory in the build tree combining untouched
# build-106 ui/Main.qml + ui/components/Live.qml with companion & Concert QML modules.
set(DJFILA_QML_STAGE "${CMAKE_CURRENT_BINARY_DIR}/qml_stage")
file(MAKE_DIRECTORY "${DJFILA_QML_STAGE}/components" "${DJFILA_QML_STAGE}/themes" "${DJFILA_QML_STAGE}/assets")

configure_file(${CMAKE_CURRENT_SOURCE_DIR}/../ui/Main.qml ${DJFILA_QML_STAGE}/Main.qml COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/../ui/components/Live.qml ${DJFILA_QML_STAGE}/components/Live.qml COPYONLY)
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/../web/assets/djfila-logo.png ${DJFILA_QML_STAGE}/assets/djfila-logo.png COPYONLY)
foreach(asset
  Phantom_Logo.svg
  Phantom_Logo.png
  Phantom_App_Icon.png
  Phantom_Emblem.svg
  Phantom_Emblem.png
  Phantom_Monochrome.svg
)
  configure_file(${CMAKE_CURRENT_SOURCE_DIR}/../assets/brand/${asset} ${DJFILA_QML_STAGE}/assets/${asset} COPYONLY)
endforeach()

file(READ "${DJFILA_QML_STAGE}/components/Live.qml" live)
string(REPLACE "*.wav *.WAV *.mp3 *.MP3)" "*.wav *.WAV *.mp3 *.MP3 *.flac *.aac *.m4a *.ogg *.opus *.aiff *.aif)" live "${live}")
string(REPLACE "live.prefs.art ||" "d.track.cover || live.prefs.art ||" live "${live}")
string(REPLACE "qrc:/web/assets/djfila-logo.png" "../assets/Phantom_App_Icon.png" live "${live}")
string(REPLACE "color: \"#070a0f\"" "color: \"#090B13\"" live "${live}")
string(REPLACE "Text { text: \"Dj\"; color: \"#ffffff\"; font.bold: true; font.italic: true; font.pixelSize: Math.max(11, parent.parent.height * 0.46) }\n            Text { text: \"Fila\"; color: \"#20d8ff\"; font.bold: true; font.italic: true; font.pixelSize: Math.max(11, parent.parent.height * 0.46) }" "Text { text: \"PHAN\"; color: \"#F1F3F7\"; font.bold: true; font.pixelSize: Math.max(10, parent.parent.height * 0.42) }\n            Text { text: \"TOM\"; color: \"#9B6DFF\"; font.bold: true; font.pixelSize: Math.max(10, parent.parent.height * 0.42) }" live "${live}")
string(REPLACE "t.wave.length" "((overview && t.smallWave) || t.wave).length" live "${live}")
string(REPLACE "t.wave.charCodeAt" "((overview && t.smallWave) || t.wave).charCodeAt" live "${live}")
file(WRITE "${DJFILA_QML_STAGE}/components/Live.qml" "${live}")
foreach(f
  AppRoot.qml
  PhantomPerformance.qml
  FourDeckView.qml
  Library.qml
  PluginEditor.qml
  OutputMatrix.qml
  ConcertMode.qml
  StageView.qml
  Soundcheck.qml
  SmartPanel.qml
  Diagnostics.qml
  PhantomLink.qml
  MidiPanel.qml
  themes/ElectricBlue.qml
  themes/PhantomTheme.qml
  components/Deck.qml
  components/Platter.qml
  components/Fader.qml
  components/LinkPanel.qml
)
  configure_file(${CMAKE_CURRENT_SOURCE_DIR}/qml/${f} ${DJFILA_QML_STAGE}/${f} COPYONLY)
endforeach()

add_library(djfila_backend STATIC
  src/studio_backend.hpp
  src/session_recovery.hpp
  src/session_recovery.cpp
  src/crash_recovery.cpp
  src/threaded_audio_sink.hpp
  src/threaded_audio_sink.cpp
  src/android_saf.hpp
  src/android_saf.cpp
  src/local_music_discovery.cpp
  src/library_scan.cpp
  src/update_verifier.hpp
  src/update_verifier.cpp
  src/phantom_link.hpp
  src/phantom_link.cpp
  src/automix.cpp
  src/library_views.cpp
  src/library_relink.cpp
  src/recording_export.cpp
  src/overview.cpp
  src/concert_controls.cpp
  src/wav_reader.cpp
  src/media.cpp
  src/midi_backend.cpp
  src/studio_backend.cpp
)

# Self-contained Qt resource bundle so Android APKs & desktop binaries never depend on build directories
qt_add_resources(djfila_backend "phantom_qml_res"
  PREFIX "/phantom"
  BASE "${DJFILA_QML_STAGE}"
  FILES
    "${DJFILA_QML_STAGE}/AppRoot.qml"
    "${DJFILA_QML_STAGE}/PhantomPerformance.qml"
    "${DJFILA_QML_STAGE}/Main.qml"
    "${DJFILA_QML_STAGE}/FourDeckView.qml"
    "${DJFILA_QML_STAGE}/Library.qml"
    "${DJFILA_QML_STAGE}/PluginEditor.qml"
    "${DJFILA_QML_STAGE}/OutputMatrix.qml"
    "${DJFILA_QML_STAGE}/ConcertMode.qml"
    "${DJFILA_QML_STAGE}/StageView.qml"
    "${DJFILA_QML_STAGE}/Soundcheck.qml"
    "${DJFILA_QML_STAGE}/SmartPanel.qml"
    "${DJFILA_QML_STAGE}/Diagnostics.qml"
    "${DJFILA_QML_STAGE}/PhantomLink.qml"
    "${DJFILA_QML_STAGE}/MidiPanel.qml"
    "${DJFILA_QML_STAGE}/themes/ElectricBlue.qml"
    "${DJFILA_QML_STAGE}/themes/PhantomTheme.qml"
    "${DJFILA_QML_STAGE}/components/Live.qml"
    "${DJFILA_QML_STAGE}/components/Deck.qml"
    "${DJFILA_QML_STAGE}/components/Platter.qml"
    "${DJFILA_QML_STAGE}/components/Fader.qml"
    "${DJFILA_QML_STAGE}/components/LinkPanel.qml"
    "${DJFILA_QML_STAGE}/assets/djfila-logo.png"
    "${DJFILA_QML_STAGE}/assets/Phantom_Logo.svg"
    "${DJFILA_QML_STAGE}/assets/Phantom_Logo.png"
    "${DJFILA_QML_STAGE}/assets/Phantom_App_Icon.png"
    "${DJFILA_QML_STAGE}/assets/Phantom_Emblem.svg"
    "${DJFILA_QML_STAGE}/assets/Phantom_Emblem.png"
    "${DJFILA_QML_STAGE}/assets/Phantom_Monochrome.svg"
)

option(DJFILA_LIBAV "Decode through installed FFmpeg libraries" ON)
if(DJFILA_LIBAV)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(LIBAV QUIET IMPORTED_TARGET libavformat>=60 libavcodec>=60 libavutil>=58 libswresample>=4)
  endif()
  if(TARGET PkgConfig::LIBAV)
    target_sources(djfila_backend PRIVATE src/local_decoder.cpp)
    target_link_libraries(djfila_backend PUBLIC PkgConfig::LIBAV)
    target_compile_definitions(djfila_backend PUBLIC DJFILA_HAS_LIBAV)
  else()
    # Direct library lookup for Windows (vcpkg / FFmpeg dev kits without pkg-config)
    find_path(LIBAV_INCLUDE_DIR libavformat/avformat.h)
    find_library(AVFORMAT_LIB NAMES avformat)
    find_library(AVCODEC_LIB NAMES avcodec)
    find_library(AVUTIL_LIB NAMES avutil)
    find_library(SWRESAMPLE_LIB NAMES swresample)
    if(LIBAV_INCLUDE_DIR AND AVFORMAT_LIB AND AVCODEC_LIB AND AVUTIL_LIB AND SWRESAMPLE_LIB)
      target_sources(djfila_backend PRIVATE src/local_decoder.cpp)
      target_include_directories(djfila_backend PUBLIC "${LIBAV_INCLUDE_DIR}")
      target_link_libraries(djfila_backend PUBLIC "${AVFORMAT_LIB}" "${AVCODEC_LIB}" "${AVUTIL_LIB}" "${SWRESAMPLE_LIB}")
      target_compile_definitions(djfila_backend PUBLIC DJFILA_HAS_LIBAV)
    endif()
  endif()
endif()

if(MSVC)
  target_compile_options(djfila_backend PRIVATE /W3 /permissive- /EHsc /utf-8)
endif()

target_include_directories(djfila_backend PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(djfila_backend PUBLIC
  djfila_audio
  Qt6::Core
  Qt6::Gui
  Qt6::Qml
  Qt6::Quick
  Qt6::QuickControls2
  Qt6::Multimedia
  Qt6::Network
)

target_compile_definitions(djfila_backend PUBLIC
  DJFILA_QML_STAGE_DIR="${DJFILA_QML_STAGE}"
)

qt_add_executable(djfila_studio MANUAL_FINALIZATION
  src/main.cpp
)
# Unified build identity across Windows and Android (single version source: PROJECT_VERSION).
set(PHANTOM_BUILD_NUMBER "" CACHE STRING "Monotonic numeric PHANTOM build identifier")
set(PHANTOM_SOURCE_COMMIT "" CACHE STRING "Exact Git source commit SHA for build metadata")
if(ANDROID AND DEFINED PHANTOM_ANDROID_VERSION_CODE AND NOT "${PHANTOM_ANDROID_VERSION_CODE}" STREQUAL "" AND "${PHANTOM_BUILD_NUMBER}" STREQUAL "")
  set(PHANTOM_BUILD_NUMBER "${PHANTOM_ANDROID_VERSION_CODE}")
endif()
if("${PHANTOM_BUILD_NUMBER}" STREQUAL "")
  set(PHANTOM_BUILD_NUMBER "109")
endif()
if(NOT PHANTOM_BUILD_NUMBER MATCHES "^[0-9]+$")
  message(FATAL_ERROR "PHANTOM_BUILD_NUMBER must be a non-negative integer, got: ${PHANTOM_BUILD_NUMBER}")
endif()
if("${PHANTOM_SOURCE_COMMIT}" STREQUAL "")
  find_package(Git QUIET)
  if(GIT_FOUND)
    execute_process(
      COMMAND "${GIT_EXECUTABLE}" -C "${CMAKE_CURRENT_SOURCE_DIR}" rev-parse HEAD
      OUTPUT_VARIABLE _phantom_git_sha
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET
      RESULT_VARIABLE _phantom_git_rc
    )
    if(_phantom_git_rc EQUAL 0 AND _phantom_git_sha MATCHES "^[0-9a-fA-F]{40}$")
      string(TOLOWER "${_phantom_git_sha}" PHANTOM_SOURCE_COMMIT)
    endif()
  endif()
endif()
if("${PHANTOM_SOURCE_COMMIT}" STREQUAL "")
  set(PHANTOM_SOURCE_COMMIT "unknown")
  set(PHANTOM_SHORT_COMMIT "unknown")
else()
  string(TOLOWER "${PHANTOM_SOURCE_COMMIT}" PHANTOM_SOURCE_COMMIT)
  string(LENGTH "${PHANTOM_SOURCE_COMMIT}" _phantom_commit_len)
  if(_phantom_commit_len GREATER 12)
    string(SUBSTRING "${PHANTOM_SOURCE_COMMIT}" 0 12 PHANTOM_SHORT_COMMIT)
  else()
    set(PHANTOM_SHORT_COMMIT "${PHANTOM_SOURCE_COMMIT}")
  endif()
endif()
set(PHANTOM_BUILD_ID "${PROJECT_VERSION}+${PHANTOM_BUILD_NUMBER}.g${PHANTOM_SHORT_COMMIT}")
target_compile_definitions(djfila_backend PRIVATE PHANTOM_RECOVERY_BUILD_CODE=${PHANTOM_BUILD_NUMBER})

if(WIN32)
  # Windows VS_VERSION_INFO 16-bit integer components must fit in 0..65535.
  math(EXPR PHANTOM_WINDOWS_RC_BUILD "${PHANTOM_BUILD_NUMBER} % 65536")
  set(PHANTOM_WINDOWS_ICON_PATH "${CMAKE_CURRENT_SOURCE_DIR}/resources/windows/phantom.ico")
  configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/resources/windows/phantom.rc.in"
    "${CMAKE_CURRENT_BINARY_DIR}/phantom.rc"
    @ONLY
  )
  target_sources(djfila_studio PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/phantom.rc")
  set_target_properties(djfila_studio PROPERTIES
    OUTPUT_NAME "PHANTOM"
    WIN32_EXECUTABLE TRUE
  )
endif()
if(ANDROID)
  set(PHANTOM_ANDROID_VERSION_CODE "${PHANTOM_BUILD_NUMBER}" CACHE STRING "Android package version code")
  set(PHANTOM_ANDROID_VERSION_NAME "${PHANTOM_BUILD_ID}" CACHE STRING "Android package version name")
  # Keep the existing ARM64 default; opt into ARM32 only with the matching NDK/Qt kit.
  set(PHANTOM_ANDROID_SELECTED_ABI "arm64-v8a")
  if(ANDROID_ABI STREQUAL "armeabi-v7a")
    set(PHANTOM_ANDROID_SELECTED_ABI "armeabi-v7a")
  endif()
  set_target_properties(djfila_studio PROPERTIES
    QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android"
    QT_ANDROID_MIN_SDK_VERSION 28
    QT_ANDROID_TARGET_SDK_VERSION 35
    QT_ANDROID_ABIS "${PHANTOM_ANDROID_SELECTED_ABI}"
    QT_ANDROID_VERSION_CODE "${PHANTOM_ANDROID_VERSION_CODE}"
    QT_ANDROID_VERSION_NAME "${PHANTOM_ANDROID_VERSION_NAME}"
  )
  # Bundle cross-compiled shared libraries for the selected Android ABI (never host Linux libs)
  set(PHANTOM_ANDROID_EXTRA_LIBS "")
  if(DEFINED PHANTOM_ANDROID_DEPS_DIR AND EXISTS "${PHANTOM_ANDROID_DEPS_DIR}/lib")
    file(GLOB _android_so_libs "${PHANTOM_ANDROID_DEPS_DIR}/lib/*.so")
    list(APPEND PHANTOM_ANDROID_EXTRA_LIBS ${_android_so_libs})
  endif()
  if(PHANTOM_ANDROID_EXTRA_LIBS)
    set_property(TARGET djfila_studio PROPERTY QT_ANDROID_EXTRA_LIBS "${PHANTOM_ANDROID_EXTRA_LIBS}")
  endif()
endif()

target_link_libraries(djfila_studio PRIVATE
  djfila_backend
)
qt_finalize_executable(djfila_studio)

if(NOT ANDROID)
  enable_testing()

  add_executable(djfila_qt_tests
    tests/qt_integration_tests.cpp
  )

  target_link_libraries(djfila_qt_tests PRIVATE
    djfila_backend
    Qt6::Test
  )

  if(WIN32)
    # Windows QtTest may write no console output. Preserve full assertion log.
    add_test(NAME djfila_qt_integration COMMAND djfila_qt_tests
      -o "${CMAKE_CURRENT_BINARY_DIR}/qt-integration-results.txt,txt")
  else()
  add_test(NAME djfila_qt_integration COMMAND djfila_qt_tests)
  endif()
  set_tests_properties(djfila_qt_integration PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  add_executable(djfila_phantom_link_tests
    tests/phantom_link_tests.cpp
  )

  target_link_libraries(djfila_phantom_link_tests PRIVATE
    djfila_backend
    Qt6::Test
  )

  add_test(NAME djfila_phantom_link COMMAND djfila_phantom_link_tests)
  set_tests_properties(djfila_phantom_link PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")

  find_package(Threads REQUIRED)
  add_executable(djfila_wav_fallback_tests tests/wav_fallback_tests.cpp src/media.cpp src/wav_reader.cpp)
  target_compile_definitions(djfila_wav_fallback_tests PRIVATE PHANTOM_TEST_WAV_FALLBACK)
  target_include_directories(djfila_wav_fallback_tests PRIVATE src ../native/include)
  target_link_libraries(djfila_wav_fallback_tests PRIVATE Qt6::Core Threads::Threads)
  add_test(NAME djfila_media_wav_fallback COMMAND djfila_wav_fallback_tests)

  add_executable(djfila_media_tests tests/media_tests.cpp)
  target_link_libraries(djfila_media_tests PRIVATE djfila_backend)
  add_test(NAME djfila_media COMMAND djfila_media_tests)
endif()

if(ANDROID)
  install(TARGETS djfila_studio
    LIBRARY DESTINATION .
    RUNTIME DESTINATION .
  )
else()
  install(TARGETS djfila_studio RUNTIME DESTINATION .)
endif()
install(DIRECTORY "${DJFILA_QML_STAGE}" DESTINATION .)
if(UNIX AND NOT APPLE AND NOT ANDROID)
  install(FILES resources/linux/phantom.desktop DESTINATION share/applications)
  install(DIRECTORY resources/linux/icons DESTINATION share)
endif()

