set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)

set(VCPKG_CMAKE_SYSTEM_NAME Linux)

# Use the system's alsa-lib at runtime; it must match the system's ALSA config
# files (see #5193).
if(PORT STREQUAL "alsa")
    set(VCPKG_LIBRARY_LINKAGE dynamic)
endif()
