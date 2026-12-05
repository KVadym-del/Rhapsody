add_executable(Rhapsody_Cook main.cpp)

if (CMAKE_VERSION VERSION_GREATER 4)
  set_property(TARGET Rhapsody_Cook PROPERTY CXX_STANDARD 26)
endif()

target_link_libraries(Rhapsody_Cook PRIVATE Rhapsody_Core Rhapsody_Assets Rhapsody_AssetCooker Rhapsody_World)

target_compile_definitions(Rhapsody_Cook PRIVATE
  RHAPSODY_DEFAULT_ASSET_ROOT="${PROJECT_SOURCE_DIR}/Assets"
  RHAPSODY_DEFAULT_SHADER_ROOT="${PROJECT_SOURCE_DIR}/Shaders"
  RHAPSODY_NRI_SHADER_INCLUDE_DIR="${RHAPSODY_NRI_SHADER_INCLUDE_DIR}"
)

if (RHAPSODY_USE_MIMALLOC)
  target_link_libraries(Rhapsody_Cook PRIVATE ${RHAPSODY_MIMALLOC_TARGET})
  target_compile_definitions(Rhapsody_Cook PRIVATE RHAPSODY_USE_MIMALLOC=1)
endif()

rhapsody_copy_dxc_runtime(Rhapsody_Cook)
