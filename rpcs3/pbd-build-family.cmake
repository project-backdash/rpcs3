# Generate pbd-build-family.h at build time. main.cpp puts it into the program, so a new commit or a local change also
# reaches an incremental build.
set(pbd_build_family_header "${CMAKE_CURRENT_SOURCE_DIR}/pbd-build-family.h")
add_custom_target(pbd_native_build_family
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE_ROOT=${CMAKE_SOURCE_DIR}"
        "-DOUTPUT_HEADER=${pbd_build_family_header}"
        "-DRELEASE_BUILD=${PBD_RELEASE_BUILD}"
        -P "${CMAKE_CURRENT_LIST_DIR}/../tools/pbd_build_family.cmake"
    BYPRODUCTS "${pbd_build_family_header}"
    VERBATIM)
add_dependencies(rpcs3 pbd_native_build_family)
set_property(SOURCE main.cpp APPEND PROPERTY OBJECT_DEPENDS "${pbd_build_family_header}")
