cmake_minimum_required(VERSION 3.16)
project(light-md-viewer VERSION 0.2.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
# A static C runtime: the .exe is the whole program.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
cmake_policy(SET CMP0091 NEW)

add_library(core STATIC
  src/app.cpp src/doc.cpp src/highlight.cpp src/layout.cpp src/settings.cpp src/util.cpp
  third_party/md4c/md4c.c third_party/md4c/entity.c)
target_compile_definitions(core PRIVATE VERSION="${PROJECT_VERSION}")

add_executable(light-md-viewer WIN32)
add_executable(tests EXCLUDE_FROM_ALL tests/tests.cpp)
target_link_libraries(light-md-viewer PRIVATE core)
target_link_libraries(tests PRIVATE core)

if(WIN32)
  string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
  target_compile_options(core PUBLIC /utf-8 /W3 /guard:cf /GR- /EHs-c- /D_HAS_EXCEPTIONS=0 /D_CRT_SECURE_NO_WARNINGS)
  target_sources(light-md-viewer PRIVATE src/main_win.cpp src/gfx_win.cpp res/app.rc)
  target_sources(tests PRIVATE src/gfx_win.cpp)
  set(libs gdi32 user32 shell32 comdlg32 ole32 advapi32 dwmapi d2d1 dwrite windowscodecs delayimp)
  target_link_libraries(light-md-viewer PRIVATE ${libs})
  target_link_libraries(tests PRIVATE ${libs})
  string(REPLACE "." "," comma "${PROJECT_VERSION}")
  set_source_files_properties(res/app.rc PROPERTIES COMPILE_DEFINITIONS "VER_COMMA=${comma},0;VER_TEXT=\"${PROJECT_VERSION}\"")
  # Loaded on first use. Opening a document needs none of them but dwmapi, which is here because it is
  # not a "known DLL": imported normally, it would be looked for beside the .exe first.
  target_link_options(light-md-viewer PRIVATE /MANIFEST:NO /OPT:REF /OPT:ICF /guard:cf /DEPENDENTLOADFLAG:0x800
    /DELAYLOAD:shell32.dll /DELAYLOAD:comdlg32.dll /DELAYLOAD:ole32.dll /DELAYLOAD:d2d1.dll /DELAYLOAD:dwrite.dll /DELAYLOAD:dwmapi.dll)
else()
  find_package(PkgConfig REQUIRED)
  find_package(Threads REQUIRED)
  pkg_check_modules(UI REQUIRED IMPORTED_TARGET x11 cairo cairo-pdf cairo-xlib pangocairo)
  target_compile_options(core PUBLIC -Wall -Wextra -Wno-missing-field-initializers $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions -fno-rtti>)
  target_sources(light-md-viewer PRIVATE src/main_linux.cpp src/gfx_linux.cpp)
  target_sources(tests PRIVATE src/gfx_linux.cpp)
  target_link_libraries(light-md-viewer PRIVATE PkgConfig::UI Threads::Threads ${CMAKE_DL_LIBS})
  target_link_libraries(tests PRIVATE PkgConfig::UI Threads::Threads ${CMAKE_DL_LIBS})
  target_link_options(light-md-viewer PRIVATE $<$<CONFIG:Release>:-s> -Wl,-z,now -Wl,--as-needed)
  install(TARGETS light-md-viewer DESTINATION bin)
  install(FILES res/light-md-viewer.desktop DESTINATION share/applications)
  install(FILES docs/icon.png DESTINATION share/icons/hicolor/256x256/apps RENAME light-md-viewer.png)
endif()
