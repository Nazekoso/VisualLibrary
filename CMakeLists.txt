cmake_minimum_required(VERSION 3.24)
project(VisualLibrarySuite LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Static CRT: no redistributable needed on the target machine.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "")
set(TP "${CMAKE_SOURCE_DIR}/third_party")
if(NOT EXISTS "${TP}/miniaudio")
  message(FATAL_ERROR "third_party is missing: run scripts/fetch-deps.ps1 first")
endif()
include(cmake/deps.cmake)

set(VL_OPTS /W4 /permissive- /utf-8 /EHsc /MP /Zc:__cplusplus /wd4100 /wd4244 /wd4267 /wd4458)
add_library(shared STATIC
  Shared/CommonInfrastructure/Common.cpp Shared/CommonInfrastructure/Settings.cpp Shared/CommonInfrastructure/Log.cpp Shared/CommonInfrastructure/Queue.cpp Shared/CommonInfrastructure/Collections.cpp
  Shared/Localization/I18n.cpp
  Shared/DesignSystem/Gfx.cpp Shared/DesignSystem/Ui.cpp Shared/DesignSystem/Access.cpp Shared/DesignSystem/Shell.cpp Shared/DesignSystem/Widgets.cpp
  Shared/WindowsIntegration/Files.cpp Shared/WindowsIntegration/Media.cpp Shared/WindowsIntegration/Assoc.cpp)
target_compile_definitions(shared PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(shared PRIVATE ${VL_OPTS})
target_link_libraries(shared PUBLIC d3d11 dxgi dxguid d2d1 dwrite dcomp dwmapi windowscodecs shell32 ole32 oleaut32 user32 gdi32 advapi32
  uxtheme uiautomationcore shlwapi propsys windowsapp comctl32 shcore)

# vl_product(<Id> "<Name>" <version> <dir> SOURCES ... LIBS ... EXTRA_RC <text>)
function(vl_product id name version dir)
  cmake_parse_arguments(A "" "EXTRA_RC" "SOURCES;LIBS" ${ARGN})
  set(P_ID ${id})
  set(P_NAME "${name}")
  set(P_VERSION ${version})
  string(REPLACE "." "," P_VERSION_C ${version})
  set(P_DIR "${CMAKE_SOURCE_DIR}/${dir}")
  set(P_BIN "${CMAKE_BINARY_DIR}/${id}")
  set(P_EXTRA_RC "${A_EXTRA_RC}")
  configure_file("${CMAKE_SOURCE_DIR}/Shared/Resources/app.manifest.in" "${P_BIN}/app.manifest" @ONLY)
  configure_file("${CMAKE_SOURCE_DIR}/Shared/Resources/app.rc.in" "${P_BIN}/app.rc" @ONLY)
  file(GLOB langs "${CMAKE_SOURCE_DIR}/Shared/Localization/lang/*.txt" "${P_DIR}/Resources/lang/*.txt")
  set_source_files_properties("${P_BIN}/app.rc" PROPERTIES OBJECT_DEPENDS "${langs};${P_DIR}/Assets/app.ico;${P_BIN}/app.manifest")
  add_executable(${id} WIN32 ${A_SOURCES} "${P_BIN}/app.rc")
  target_compile_definitions(${id} PRIVATE APP_VERSION=L"${version}" APP_CHANNEL=L"${CHANNEL}")
  target_compile_options(${id} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${VL_OPTS}>)
  target_link_libraries(${id} PRIVATE shared ${A_LIBS})
  target_link_options(${id} PRIVATE /MANIFEST:NO /DYNAMICBASE /NXCOMPAT /CETCOMPAT)
  set_target_properties(${id} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/${id}")
endfunction()

# Each product has its own version and is published on its own (docs/RELEASES.md).
set(V_VisualLibrary 0.5.2)
set(V_LummyVisual 0.5.2)
set(V_SonataVisual 0.5.2)
set(V_FramedVisual 0.5.2)
set(CHANNEL beta)      # shown beside the version; empty in a stable one

# The updates every application looks for: GitHub repository and key that signs them.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS repository.txt VisualLibrary/Resources/public-key.txt)
file(STRINGS repository.txt VL_REPO LIMIT_COUNT 1)
file(READ VisualLibrary/Resources/public-key.txt VL_KEY)
add_library(updates STATIC Shared/Updates/Updates.cpp)
target_compile_options(updates PRIVATE ${VL_OPTS})
target_link_libraries(updates PUBLIC vl_core)

foreach(p FramedVisual LummyVisual SonataVisual VisualLibrary Tests)
  if(EXISTS "${CMAKE_SOURCE_DIR}/${p}/CMakeLists.txt")
    add_subdirectory(${p})
  endif()
endforeach()
