add_executable(Rhapsody_Entry "main.cpp")

if (CMAKE_VERSION VERSION_GREATER 4)
  set_property(TARGET Rhapsody_Entry PROPERTY CXX_STANDARD 26)
endif()

target_link_libraries(Rhapsody_Entry PRIVATE
  Rhapsody_Core
  Rhapsody_Window
  Rhapsody_Renderer
  Rhapsody_Editor
  Rhapsody_Assets
  Rhapsody_World
)

target_compile_definitions(Rhapsody_Entry PRIVATE
  RHAPSODY_DEFAULT_PROJECT_FILE="${PROJECT_SOURCE_DIR}/Game.rhproject"
  RHAPSODY_ENGINE_SHADER_DIR="${PROJECT_SOURCE_DIR}/Shaders"
  RHAPSODY_NRI_SHADER_INCLUDE_DIR="${RHAPSODY_NRI_SHADER_INCLUDE_DIR}"
)

if (RHAPSODY_USE_MIMALLOC)
  target_link_libraries(Rhapsody_Entry PRIVATE ${RHAPSODY_MIMALLOC_TARGET})
  target_compile_definitions(Rhapsody_Entry PRIVATE RHAPSODY_USE_MIMALLOC=1)
endif()

if (RHAPSODY_ENABLE_ASSET_COOKER)
  target_link_libraries(Rhapsody_Entry PRIVATE Rhapsody_AssetCooker)
  target_compile_definitions(Rhapsody_Entry PRIVATE RHAPSODY_WITH_ASSET_COOKER=1)
  rhapsody_copy_dxc_runtime(Rhapsody_Entry)
endif()
