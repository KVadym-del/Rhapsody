add_library(Rhapsody_AssetCooker STATIC
  AssetCooker.cpp
  AssetCooker.hpp
  FbxImporter.cpp
  GltfImporter.cpp
  Importers.hpp
  MeshCooker.cpp
  MeshCooker.hpp
  ShaderCompiler.cpp
  ShaderCompiler.hpp
  TextureCooker.cpp
  TextureCooker.hpp
)

if (CMAKE_VERSION VERSION_GREATER 4)
  set_property(TARGET Rhapsody_AssetCooker PROPERTY CXX_STANDARD 26)
endif()

target_include_directories(Rhapsody_AssetCooker PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

include(FetchContent)

set(FASTGLTF_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(FASTGLTF_ENABLE_TESTS   OFF CACHE BOOL "" FORCE)
FetchContent_Declare(
  fastgltf
  URL      https://github.com/spnda/fastgltf/archive/refs/tags/v1.0.1.zip
  URL_HASH SHA256=6cfe158e51594071326921f7a553e8388718e159054945441a3a315a22a0a56d
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SYSTEM
  EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(fastgltf)

FetchContent_Declare(
  ufbx
  URL      https://github.com/ufbx/ufbx/archive/refs/tags/v0.23.1.zip
  URL_HASH SHA256=3e5d8219f5b634fd374949808206eba1a1da49b2b2e3ee31ff0bd228c0abd469
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  SYSTEM
  EXCLUDE_FROM_ALL
)
FetchContent_MakeAvailable(ufbx)

if (NOT TARGET ufbx)
  add_library(ufbx STATIC ${ufbx_SOURCE_DIR}/ufbx.c ${ufbx_SOURCE_DIR}/ufbx.h)
  target_include_directories(ufbx SYSTEM PUBLIC ${ufbx_SOURCE_DIR})
  if (CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    target_compile_options(ufbx PRIVATE /w)
  else()
    target_compile_options(ufbx PRIVATE -w)
  endif()
endif()

find_package(directxtex CONFIG REQUIRED)
find_package(directx-dxc CONFIG REQUIRED)
find_package(meshoptimizer CONFIG REQUIRED)

target_link_libraries(Rhapsody_AssetCooker
  PUBLIC
    Rhapsody_Assets
  PRIVATE
    Rhapsody_World
    fastgltf::fastgltf
    ufbx
    Microsoft::DirectXTex
    Microsoft::DirectXShaderCompiler
    meshoptimizer::meshoptimizer
)

if (WIN32)
  target_link_libraries(Rhapsody_AssetCooker PRIVATE d3dcompiler ole32 windowscodecs)
endif()

if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
  execute_process(
    COMMAND ${CMAKE_CXX_COMPILER} /clang:--rtlib=compiler-rt /clang:-print-libgcc-file-name
    OUTPUT_VARIABLE _rh_clang_builtins
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
  )
  if (EXISTS "${_rh_clang_builtins}")
    target_link_libraries(Rhapsody_AssetCooker PRIVATE "${_rh_clang_builtins}")
  endif()
endif()

get_target_property(_rh_dxc_dll Microsoft::DirectXShaderCompiler IMPORTED_LOCATION_DEBUG)
get_filename_component(_rh_dxc_dir "${_rh_dxc_dll}" DIRECTORY)
set(RHAPSODY_DXC_RUNTIME_DLLS "${_rh_dxc_dir}/dxcompiler.dll" "${_rh_dxc_dir}/dxil.dll" CACHE INTERNAL "")

function(rhapsody_copy_dxc_runtime target)
  if (NOT WIN32)
    return()
  endif()
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${RHAPSODY_DXC_RUNTIME_DLLS} $<TARGET_FILE_DIR:${target}>
    COMMENT "Copying DXC runtime next to ${target}"
    VERBATIM
  )
endfunction()
