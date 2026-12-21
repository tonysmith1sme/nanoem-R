# Keep third-party build and install options local to the geometry cache SDK.
function(nanoem_build_alembic)
  include(FetchContent)
  set(BUILD_SHARED_LIBS OFF)
  set(BUILD_STATIC_LIBS ON)
  set(BUILD_TESTING OFF)
  set(IMATH_INSTALL OFF)
  set(IMATH_INSTALL_PKG_CONFIG OFF)
  set(HDF5_ENABLE_SZIP_SUPPORT OFF)
  set(HDF5_ENABLE_Z_LIB_SUPPORT ON)
  set(HDF5_BUILD_HL_LIB OFF)
  set(HDF5_BUILD_EXAMPLES OFF)
  set(HDF5_BUILD_TOOLS OFF)
  set(HDF5_NO_PACKAGES ON)
  set(HDF5_INSTALL_NO_DEVELOPMENT ON)
  set(H5_ZLIB_HEADER zlib.h)
  set(H5_ZLIB_INCLUDE_DIRS "${ZLIB_INCLUDE_DIR}")
  set(CMAKE_CXX_STANDARD 14)
  if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
  endif()
  FetchContent_Declare(imath
    URL https://codeload.github.com/AcademySoftwareFoundation/Imath/tar.gz/refs/tags/v3.2.3
    URL_HASH SHA256=e10c12b3f21f45bf08e09d4215d9c7691368d747beebd840de0b6fefed2df9f8)
  FetchContent_Declare(hdf5
    URL https://codeload.github.com/HDFGroup/hdf5/tar.gz/refs/tags/hdf5_1.14.6
    URL_HASH SHA256=09ee1c671a87401a5201c06106650f62badeea5a3b3941e9b1e2e1e08317357f)
  # Build the SDK sources directly. Its standalone project requires a newer
  # CMake and searches for an installed HDF5, even for an in-tree static build.
  FetchContent_Declare(alembic
    URL https://codeload.github.com/alembic/alembic/tar.gz/refs/tags/1.8.13
    URL_HASH SHA256=cbef011ec3db5f5a003bde073660a34f245178a235d2c459d1bc302c1553eea7
    SOURCE_SUBDIR lib/Alembic/Util/include-only)
  FetchContent_MakeAvailable(imath hdf5 alembic)
  set(PROJECT_VERSION_MAJOR 1)
  set(PROJECT_VERSION_MINOR 8)
  set(PROJECT_VERSION_PATCH 13)
  set(ALEMBIC_WITH_HDF5 ON)
  configure_file("${alembic_SOURCE_DIR}/lib/Alembic/Util/Config.h.in"
                 "${alembic_BINARY_DIR}/Alembic/Util/Config.h")
  file(GLOB sources "${alembic_SOURCE_DIR}/lib/Alembic/*/*.cpp")
  add_library(nanoem_alembic STATIC ${sources})
  target_include_directories(nanoem_alembic SYSTEM PUBLIC
    "${alembic_SOURCE_DIR}/lib" "${alembic_BINARY_DIR}" "${imath_SOURCE_DIR}/src")
  target_compile_definitions(nanoem_alembic PRIVATE H5_USE_18_API)
  if(MSVC)
    target_compile_options(nanoem_alembic PRIVATE /utf-8 /MP8)
  endif()
  target_link_libraries(nanoem_alembic PUBLIC Imath::Imath PRIVATE hdf5-static
    optimized "${ZLIB_LIBRARY_RELEASE}" debug "${ZLIB_LIBRARY_DEBUG}")
  set_target_properties(nanoem_alembic PROPERTIES FOLDER dependencies)
  install(FILES "${alembic_SOURCE_DIR}/LICENSE.txt" DESTINATION licenses/Alembic)
  install(FILES "${imath_SOURCE_DIR}/LICENSE.md" DESTINATION licenses/Imath)
  install(FILES "${hdf5_SOURCE_DIR}/COPYING" "${hdf5_SOURCE_DIR}/COPYING_LBNL_HDF5" DESTINATION licenses/HDF5)
endfunction()
