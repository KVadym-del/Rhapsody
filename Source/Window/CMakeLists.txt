add_library(Rhapsody_Window STATIC 
	Window.cpp
	Window.hpp
)

if (CMAKE_VERSION VERSION_GREATER 4)
  set_property(TARGET Rhapsody_Window PROPERTY CXX_STANDARD 26)
endif()

target_include_directories(Rhapsody_Window PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

find_package(glfw3 CONFIG REQUIRED)

target_link_libraries(Rhapsody_Window PRIVATE
	Rhapsody_Core
	glfw
)