cmake_minimum_required(VERSION 3.20)
project(djfila_native_audio VERSION 0.6.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(unofficial-sqlite3 CONFIG QUIET)
if(TARGET unofficial::sqlite3::sqlite3)
  set(SQLITE3_TARGET unofficial::sqlite3::sqlite3)
else()
  find_library(SQLITE3_LIB NAMES sqlite3 REQUIRED)
  find_path(SQLITE3_INCLUDE_DIR sqlite3.h)
  set(SQLITE3_TARGET ${SQLITE3_LIB})
endif()

add_library(djfila_audio STATIC
  src/plugin_rack.cpp
  src/audio_engine.cpp
  src/smart_engine.cpp
  src/soundcheck.cpp
  src/soundboard.cpp
  src/multitrack_recorder.cpp
  src/phantom_link_crypto.cpp
  src/midi_controller.cpp
)
add_library(phantom_core ALIAS djfila_audio)

target_include_directories(djfila_audio PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  $<$<BOOL:${SQLITE3_INCLUDE_DIR}>:${SQLITE3_INCLUDE_DIR}>
)

target_link_libraries(djfila_audio PUBLIC
  ${SQLITE3_TARGET}
  OpenSSL::Crypto
  Threads::Threads
)
if(WIN32)
  target_compile_definitions(djfila_audio PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
  target_link_libraries(djfila_audio PUBLIC ws2_32 crypt32 bcrypt winmm)
endif()

if(MSVC)
  target_compile_options(djfila_audio PRIVATE /O2 /W3 /permissive- /EHsc /utf-8)
else()
  target_compile_options(djfila_audio PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
endif()

enable_testing()

add_executable(djfila_audio_tests
  tests/audio_engine_tests.cpp
)

target_link_libraries(djfila_audio_tests PRIVATE djfila_audio)
if(MSVC)
  target_compile_options(djfila_audio_tests PRIVATE /O2 /W3 /permissive- /EHsc /utf-8 /UNDEBUG)
else()
  target_compile_options(djfila_audio_tests PRIVATE -O2 -Wall -Wextra -UNDEBUG)
endif()

add_test(NAME djfila_audio_signal_suite COMMAND djfila_audio_tests)

add_executable(djfila_concert_soak EXCLUDE_FROM_ALL tests/concert_soak.cpp)
target_link_libraries(djfila_concert_soak PRIVATE djfila_audio)

add_executable(djfila_recording_rollover EXCLUDE_FROM_ALL tests/recording_rollover.cpp)
target_link_libraries(djfila_recording_rollover PRIVATE djfila_audio)
