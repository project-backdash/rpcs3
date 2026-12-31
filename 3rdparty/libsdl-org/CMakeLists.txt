# Modified by Project Backdash, 2026-12-10.
option(SDL_SHARED "Build a shared version of the library" OFF)
option(SDL_STATIC "Build a static version of the library" ON)
option(SDL_TEST_LIBRARY "Build the SDL3_test library" OFF)
add_subdirectory(SDL EXCLUDE_FROM_ALL)

# Dynamically loaded X11 extensions still need headers from their discovered SDKs.
foreach(component Xss Xtst)
    if(X11_${component}_INCLUDE_PATH)
        target_include_directories(SDL3-static SYSTEM PRIVATE "${X11_${component}_INCLUDE_PATH}")
    endif()
endforeach()
