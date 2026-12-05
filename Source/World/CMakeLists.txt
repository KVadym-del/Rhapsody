add_library(Rhapsody_World STATIC
  AssetRegistry.cpp
  AssetRegistry.hpp
  Guid.cpp
  Guid.hpp
  LevelFormat.cpp
  LevelFormat.hpp
  Project.cpp
  Project.hpp
  SceneGraph.cpp
  SceneGraph.hpp
  Serialization.hpp
)

if (CMAKE_VERSION VERSION_GREATER 4)
  set_property(TARGET Rhapsody_World PROPERTY CXX_STANDARD 26)
endif()

target_include_directories(Rhapsody_World PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

find_package(EnTT CONFIG REQUIRED)
find_package(glaze CONFIG REQUIRED)

target_link_libraries(Rhapsody_World
  PUBLIC
    Rhapsody_Core
    Rhapsody_Assets
    EnTT::EnTT
  PRIVATE
    glaze::glaze
)
