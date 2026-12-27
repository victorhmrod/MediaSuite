# The programs scripts/build-android.py compiles itself: `blender` (model3d.cpp), over Assimp and meshoptimizer.
cmake_minimum_required(VERSION 3.24)
project(MediaSuiteAndroidTools LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
foreach(option ASSIMP_BUILD_TESTS ASSIMP_BUILD_ASSIMP_TOOLS ASSIMP_WARNINGS_AS_ERRORS ASSIMP_BUILD_ZLIB ASSIMP_BUILD_USE_CCACHE
        ASSIMP_INSTALL ASSIMP_BUILD_ALL_IMPORTERS_BY_DEFAULT ASSIMP_BUILD_ALL_EXPORTERS_BY_DEFAULT)
    set(${option} OFF CACHE BOOL "" FORCE)
endforeach()
foreach(format OBJ FBX GLTF STL PLY COLLADA)
    set(ASSIMP_BUILD_${format}_IMPORTER ON CACHE BOOL "" FORCE)
    set(ASSIMP_BUILD_${format}_EXPORTER ON CACHE BOOL "" FORCE)
endforeach()
add_subdirectory("${ASSIMP_DIR}" assimp EXCLUDE_FROM_ALL)

file(GLOB MESHOPTIMIZER_SOURCES "${MESHOPTIMIZER_DIR}/src/*.cpp")
add_executable(model3d model3d.cpp ${MESHOPTIMIZER_SOURCES})
target_include_directories(model3d PRIVATE "${MESHOPTIMIZER_DIR}/src")
target_link_libraries(model3d PRIVATE assimp)
