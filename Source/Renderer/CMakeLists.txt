add_library(Rhapsody_Renderer STATIC
  Renderer.cpp
  Renderer.hpp
  Scene.cpp
  Scene.hpp
  NRI.hpp
)

if (CMAKE_VERSION VERSION_GREATER 4)
  set_property(TARGET Rhapsody_Renderer PROPERTY CXX_STANDARD 26)
endif()

target_include_directories(Rhapsody_Renderer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(Rhapsody_Renderer PUBLIC
  Rhapsody_Core
  Rhapsody_Window
  Rhapsody_Assets
)

find_package(directxmath CONFIG REQUIRED)

include(FetchContent)

set(CMAKE_CXX_STANDARD 20)

set(NRI_STATIC_LIBRARY         ON  CACHE BOOL "" FORCE)
set(NRI_ENABLE_D3D11_SUPPORT   ON  CACHE BOOL "" FORCE)
set(NRI_ENABLE_D3D12_SUPPORT   ON  CACHE BOOL "" FORCE)
set(NRI_ENABLE_VK_SUPPORT      ON  CACHE BOOL "" FORCE)
set(NRI_ENABLE_WGPU_SUPPORT    OFF CACHE BOOL "" FORCE)
set(NRI_ENABLE_IMGUI_EXTENSION ON  CACHE BOOL "" FORCE)

if(UNIX AND NOT APPLE)
  set(NRI_ENABLE_WAYLAND_SUPPORT ON CACHE BOOL "" FORCE)
  set(NRI_ENABLE_XLIB_SUPPORT    ON CACHE BOOL "" FORCE)
endif()

FetchContent_Declare(
  NRI
  URL      https://github.com/NVIDIA-RTX/NRI/archive/refs/tags/v191.zip
  URL_HASH SHA256=c5e7d40390ad8a9c220e0666ec84338c87ebd05956f157eb8e4b7e1de9057e1e
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  GIT_SHALLOW    TRUE
  SYSTEM
  EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(NRI)

if (CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  target_compile_options(NRI_Shared PUBLIC /WX- -Wno-missing-field-initializers)
endif()

target_link_libraries(Rhapsody_Renderer PUBLIC
  NRI
  Microsoft::DirectXMath
)

set(RHAPSODY_NRI_SHADER_INCLUDE_DIR "${nri_SOURCE_DIR}/Include" CACHE INTERNAL "")

file(GLOB RHAPSODY_SHADER_SOURCES CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/Shaders/*.hlsl ${PROJECT_SOURCE_DIR}/Shaders/*.hlsli)
add_custom_target(Rhapsody_Shaders SOURCES ${RHAPSODY_SHADER_SOURCES})
