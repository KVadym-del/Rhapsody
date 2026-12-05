add_library(Rhapsody_Core STATIC
    Log.cpp
    Log.hpp
    Expected.hpp
    Types.hpp
    Config.cpp
    Config.hpp
    FastIO.hpp
    Windows.cpp
    POSIX.cpp
    Detail.hpp
    Common.cpp
    Paths.cpp
    Paths.hpp
)

if (CMAKE_VERSION VERSION_GREATER 4)
  set_property(TARGET Rhapsody_Core PROPERTY CXX_STANDARD 26)
endif()

target_include_directories(Rhapsody_Core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

find_package(fmt CONFIG REQUIRED)
find_package(quill CONFIG REQUIRED)
find_package(glaze CONFIG REQUIRED)

target_link_libraries(Rhapsody_Core PUBLIC fmt::fmt)
target_link_libraries(Rhapsody_Core PRIVATE
    quill::quill
    glaze::glaze
)

if (RHAPSODY_USE_MIMALLOC)
  target_link_libraries(Rhapsody_Core PRIVATE ${RHAPSODY_MIMALLOC_TARGET})
  target_compile_definitions(Rhapsody_Core PRIVATE RHAPSODY_USE_MIMALLOC=1)
endif()

if (WIN32)
  target_link_libraries(Rhapsody_Core PRIVATE shell32 ole32)
endif()

if (UNIX AND NOT APPLE)
  find_package(PkgConfig QUIET)
  if (PkgConfig_FOUND)
    pkg_check_modules(LIBURING QUIET IMPORTED_TARGET liburing)
  endif()
  if (LIBURING_FOUND)
    target_link_libraries(Rhapsody_Core PRIVATE PkgConfig::LIBURING)
    target_compile_definitions(Rhapsody_Core PRIVATE RHAPSODY_HAVE_LIBURING=1)
  endif()
endif()
