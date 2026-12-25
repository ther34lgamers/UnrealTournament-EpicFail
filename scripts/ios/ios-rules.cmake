# Read after CMake's Darwin platform rules (CMAKE_USER_MAKE_RULES_OVERRIDE of ios-arm64.cmake). On a Linux host CMake cannot
# ask sw_vers for the OS version, so Darwin.cmake leaves the rpath flag unset and @rpath install names are refused.
set(CMAKE_SHARED_LIBRARY_RUNTIME_C_FLAG "-Wl,-rpath,")
