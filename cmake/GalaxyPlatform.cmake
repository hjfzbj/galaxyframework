# GalaxyPlatform.cmake
# Platform/compiler triplet detection shared by the main project and
# third_party. Matches the six directories defined in section 1.2
# "Compiler directory dimension" of server_design.md:
#   linux-x64-gcc, linux-x64-clang,
#   windows-x64-msvc, windows-x64-mingw,
#   macos-x64-clang, macos-arm64-clang
#
# Output variable: GALAXY_PLATFORM_TRIPLE

function(galaxy_detect_platform_triple OUT_VAR)
    if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
        set(_plat "linux")
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
        set(_plat "windows")
    elseif(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
        set(_plat "macos")
    else()
        message(FATAL_ERROR "Unsupported host platform: ${CMAKE_HOST_SYSTEM_NAME}")
    endif()

    if(CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "x86_64" OR
       CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "AMD64")
        set(_arch "x64")
    elseif(CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "aarch64" OR
           CMAKE_HOST_SYSTEM_PROCESSOR STREQUAL "arm64")
        set(_arch "arm64")
    else()
        message(FATAL_ERROR "Unsupported host architecture: ${CMAKE_HOST_SYSTEM_PROCESSOR}")
    endif()

    # Pick the compiler flavour. MinGW must be tested FIRST: MinGW-w64 GCC
    # reports CMAKE_CXX_COMPILER_ID == "GNU", so it would otherwise match the
    # gcc branch and yield the illegal "windows-x64-gcc" triplet instead of the
    # mandated "windows-x64-mingw" (section 1.2 compiler-directory dimension).
    if(MINGW)
        set(_comp "mingw")
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(_comp "gcc")
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR
           CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
        set(_comp "clang")
    elseif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        set(_comp "msvc")
    else()
        message(FATAL_ERROR "Cannot infer compiler flavour from CMAKE_CXX_COMPILER_ID='${CMAKE_CXX_COMPILER_ID}'")
    endif()

    set(${OUT_VAR} "${_plat}-${_arch}-${_comp}" PARENT_SCOPE)
endfunction()
