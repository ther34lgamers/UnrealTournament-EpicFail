# CMake toolchain for the iOS port's third-party dylibs (scripts/build-ios-deps.sh): thin arm64 iOS, built on
# Linux without Xcode or xcrun. clang 18 compiles for arm64-apple-ios<minos> against the iPhoneOS SDK's headers; Mach-O lld
# (called by clang through --ld-path) links against the SDK's .tbd stubs.
# Set by the caller (-D):
#   UT_IOS_SDK          the SDK folder (build/tools/ios-sdk/iPhoneOS16.5.sdk)
#   UT_IOS_MINOS        the deployment target (15.0)
#   UT_IOS_LD64         ld64.lld
#   UT_IOS_PREFIX_MAP   optional: compiler options that map the source and build folders to short names
#   UT_IOS_CMAKE_SYSTEM optional: Darwin, for a project whose CMake files know Darwin but not iOS (libsndfile picks its
#                       export list by that name). The target triple alone then makes the platform iOS, and CMake adds
#                       no -mmacosx-version-min.
if(UT_IOS_CMAKE_SYSTEM STREQUAL "Darwin")
  set(CMAKE_SYSTEM_NAME Darwin)
else()
  set(CMAKE_SYSTEM_NAME iOS)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "${UT_IOS_MINOS}")
endif()
set(CMAKE_SYSTEM_PROCESSOR arm64)
set(CMAKE_OSX_ARCHITECTURES arm64)
set(CMAKE_OSX_SYSROOT "${UT_IOS_SDK}")

set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_OBJC_COMPILER clang)
set(CMAKE_OBJCXX_COMPILER clang++)
foreach(lang C CXX OBJC OBJCXX ASM)
  set(CMAKE_${lang}_COMPILER_TARGET "arm64-apple-ios${UT_IOS_MINOS}")
  set(CMAKE_${lang}_FLAGS_INIT "${UT_IOS_PREFIX_MAP}")
endforeach()
set(CMAKE_AR /usr/bin/llvm-ar-18 CACHE FILEPATH "")
set(CMAKE_RANLIB /usr/bin/llvm-ranlib-18 CACHE FILEPATH "")
set(CMAKE_NM /usr/bin/llvm-nm-18 CACHE FILEPATH "")
set(CMAKE_INSTALL_NAME_TOOL /usr/bin/llvm-install-name-tool-18 CACHE FILEPATH "")
set(CMAKE_LINKER "${UT_IOS_LD64}" CACHE FILEPATH "")
foreach(kind EXE SHARED MODULE)
  set(CMAKE_${kind}_LINKER_FLAGS_INIT "-fuse-ld=lld --ld-path=${UT_IOS_LD64}")
endforeach()

# headers, libraries and packages from the SDK only, never from the Linux host
set(CMAKE_FIND_ROOT_PATH "${UT_IOS_SDK}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_FIND_FRAMEWORK FIRST)
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES UT_IOS_SDK UT_IOS_MINOS UT_IOS_LD64 UT_IOS_PREFIX_MAP UT_IOS_CMAKE_SYSTEM)

# the install names the re-targeted executable loads are @rpath/<file>: give them in the build tree, no install step
set(CMAKE_INSTALL_NAME_DIR "@rpath" CACHE STRING "")
set(CMAKE_BUILD_WITH_INSTALL_NAME_DIR ON CACHE BOOL "")
# read after CMake's Darwin rules (see that file)
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CMAKE_CURRENT_LIST_DIR}/ios-rules.cmake")
