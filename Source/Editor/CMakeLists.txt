add_library(Rhapsody_Editor STATIC
  Editor.cpp
  Editor.hpp
  EditorWindow.hpp
  StatsWindow.cpp
  StatsWindow.hpp
)

if (CMAKE_VERSION VERSION_GREATER 4)
  set_property(TARGET Rhapsody_Editor PROPERTY CXX_STANDARD 26)
endif()

target_include_directories(Rhapsody_Editor PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

find_package(imgui CONFIG REQUIRED)
find_package(glfw3 CONFIG REQUIRED)

target_link_libraries(Rhapsody_Editor PUBLIC
  Rhapsody_Core
  Rhapsody_Window
  Rhapsody_Renderer
  imgui::imgui
)

target_link_libraries(Rhapsody_Editor PRIVATE
  glfw
)
