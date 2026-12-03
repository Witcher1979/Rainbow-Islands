# TEST ONLY: stand-in SDL2 package (stub header + system libSDL2 runtime) for environments without SDL2 dev files.
set(SDL2_FOUND TRUE)
add_library(SDL2::SDL2 UNKNOWN IMPORTED)
set_target_properties(SDL2::SDL2 PROPERTIES
  IMPORTED_LOCATION /usr/lib/x86_64-linux-gnu/libSDL2-2.0.so.0
  INTERFACE_INCLUDE_DIRECTORIES ${CMAKE_CURRENT_LIST_DIR}/..
  INTERFACE_COMPILE_DEFINITIONS RI_SDL_STUB)
