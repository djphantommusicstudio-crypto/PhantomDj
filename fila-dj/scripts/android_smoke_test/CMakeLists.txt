cmake_minimum_required(VERSION 3.20)
project(phantom_android_smoke VERSION 0.1.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Qml Quick)
qt_standard_project_setup(REQUIRES 6.8)
qt_add_executable(phantom_smoke MANUAL_FINALIZATION main.cpp)
qt_add_resources(phantom_smoke "smoke_res" PREFIX "/smoke" FILES Main.qml)
if(ANDROID)
  set_target_properties(phantom_smoke PROPERTIES
    QT_ANDROID_MIN_SDK_VERSION 28
    QT_ANDROID_TARGET_SDK_VERSION 35
    QT_ANDROID_ABIS "arm64-v8a"
    QT_ANDROID_PACKAGE_NAME "org.filadj.smoke"
  )
endif()
target_link_libraries(phantom_smoke PRIVATE Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick)
qt_finalize_executable(phantom_smoke)
