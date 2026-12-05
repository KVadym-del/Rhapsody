add_library(Rhapsody_Assets STATIC
    AssetFormat.hpp
    AssetSystem.cpp
    AssetSystem.hpp
    AssetTypes.cpp
    AssetTypes.hpp
    Blob.cpp
    Blob.hpp
    DerivedDataCache.cpp
    DerivedDataCache.hpp
    FileIO.cpp
    FileIO.hpp
    Hash.cpp
    Hash.hpp
    MeshPacking.hpp
    PackFile.cpp
    PackFile.hpp
)

if (CMAKE_VERSION VERSION_GREATER 4)
  set_property(TARGET Rhapsody_Assets PROPERTY CXX_STANDARD 26)
endif()

target_include_directories(Rhapsody_Assets PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

find_package(zstd CONFIG REQUIRED)
find_package(xxHash CONFIG REQUIRED)
find_package(meshoptimizer CONFIG REQUIRED)
find_package(directxmath CONFIG REQUIRED)

target_link_libraries(Rhapsody_Assets
    PUBLIC
        Rhapsody_Core
        Microsoft::DirectXMath
    PRIVATE
        $<IF:$<TARGET_EXISTS:zstd::libzstd_shared>,zstd::libzstd_shared,zstd::libzstd_static>
        xxHash::xxhash
        meshoptimizer::meshoptimizer
)
