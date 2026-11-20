cmake_minimum_required(VERSION 3.20)
project(reaper_consolelooper LANGUAGES CXX OBJCXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 17)
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")

set(SDK ${CMAKE_SOURCE_DIR}/vendor/reaper-sdk)  # contains sdk/ and WDL/ (see setup.sh)

add_library(reaper_consolelooper SHARED
  src/engine.cpp src/ui.cpp src/main.cpp src/swell_modstub.mm)

target_include_directories(reaper_consolelooper PRIVATE src ${SDK}/sdk ${SDK})
target_compile_definitions(reaper_consolelooper PRIVATE SWELL_PROVIDED_BY_APP WDL_NO_DEFINE_MINMAX)
target_compile_options(reaper_consolelooper PRIVATE -fvisibility=hidden -Wall)
target_link_libraries(reaper_consolelooper PRIVATE "-framework Cocoa")
set_target_properties(reaper_consolelooper PROPERTIES PREFIX "" SUFFIX ".dylib")

# Optional: copy straight into REAPER's UserPlugins after building
add_custom_command(TARGET reaper_consolelooper POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:reaper_consolelooper>
          "$ENV{HOME}/Library/Application Support/REAPER/UserPlugins/")
