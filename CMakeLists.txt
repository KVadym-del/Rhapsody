cmake_minimum_required (VERSION 4.0)

project(Rhapsody LANGUAGES C CXX)

if (POLICY CMP0141)
  cmake_policy(SET CMP0141 NEW)
  set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<IF:$<AND:$<C_COMPILER_ID:MSVC>,$<CXX_COMPILER_ID:MSVC>>,$<$<CONFIG:Debug,RelWithDebInfo>:EditAndContinue>,$<$<CONFIG:Debug,RelWithDebInfo>:ProgramDatabase>>")
endif()

project ("Rhapsody")

# ON: the game cooks shaders / textures / meshes from source on demand (development).
# OFF: the game only reads cooked packs and the cache (shipping); Rhapsody_Cook is not built.
option(RHAPSODY_ENABLE_ASSET_COOKER "Build the asset cooker into the game and build the cook tool" ON)

# ON: FastIO's aligned buffers come from mimalloc, and Rhapsody_Cook routes every C++ new/delete to it.
# OFF: CRT heap everywhere (the Segment Heap on Windows). Flip it to A/B a cook.
option(RHAPSODY_USE_MIMALLOC "Use mimalloc for aligned I/O buffers and the cook tool's new/delete" ON)

if (RHAPSODY_USE_MIMALLOC)
  find_package(mimalloc CONFIG REQUIRED)
  # vcpkg builds one of the two, depending on the triplet's linkage.
  if (TARGET mimalloc-static)
    set(RHAPSODY_MIMALLOC_TARGET mimalloc-static)
  else()
    set(RHAPSODY_MIMALLOC_TARGET mimalloc)
  endif()
endif()

# Rhapsody_Core
add_subdirectory("Source/Core")
# Rhapsody_Assets (runtime: formats, cache, packs)
add_subdirectory("Source/Assets")
# Rhapsody_World (project file, asset registry, EnTT scene hierarchy, levels)
add_subdirectory("Source/World")
# Rhapsody_AssetCooker (DXC/FXC, DirectXTex, fastgltf, ufbx, meshoptimizer)
if (RHAPSODY_ENABLE_ASSET_COOKER)
  add_subdirectory("Source/AssetCooker")
endif()
# Rhapsody_Window
add_subdirectory("Source/Window")
# Rhapsody_Renderer
add_subdirectory("Source/Renderer")
# Rhapsody_Editor
add_subdirectory("Source/Editor")
# Rhapsody_Entry
add_subdirectory("Source/Entry")
# Rhapsody_Cook (offline cooker / packer)
if (RHAPSODY_ENABLE_ASSET_COOKER)
  add_subdirectory("Source/Tools/Cook")
endif()
