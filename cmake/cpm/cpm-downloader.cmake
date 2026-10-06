# A project that consumes Varn through CPM has loaded CPM already, so Varn uses that CPM and downloads nothing, provided it is no older than the CPM that Varn pins.
# Built on its own, Varn takes CPM from its release, checked against its SHA-256, and a copy already in place that does not match is downloaded again.
# Reference: https://github.com/cpm-cmake/CPM.cmake

set(CPM_DOWNLOAD_VERSION 0.43.2)
set(CPM_DOWNLOAD_HASH 49a3bef91ceb65bb66d57255e12d1ffd22abc2f6408fa9fe4534c544a2f232aa)

if(COMMAND CPMAddPackage)
    if(CPM_VERSION VERSION_LESS CPM_DOWNLOAD_VERSION)
        message(FATAL_ERROR "Varn needs CPM ${CPM_DOWNLOAD_VERSION} or newer, and the project that includes it loads CPM ${CPM_VERSION}. Load a newer CPM before Varn.")
    endif()
    return()
endif()

if(CPM_SOURCE_CACHE)
    set(CPM_DOWNLOAD_LOCATION "${CPM_SOURCE_CACHE}/cpm/CPM_${CPM_DOWNLOAD_VERSION}.cmake")
elseif(DEFINED ENV{CPM_SOURCE_CACHE})
    set(CPM_DOWNLOAD_LOCATION "$ENV{CPM_SOURCE_CACHE}/cpm/CPM_${CPM_DOWNLOAD_VERSION}.cmake")
else()
    set(CPM_DOWNLOAD_LOCATION "${CMAKE_BINARY_DIR}/cmake/CPM_${CPM_DOWNLOAD_VERSION}.cmake")
endif()

# A path given with a tilde is expanded before it is read.
get_filename_component(CPM_DOWNLOAD_LOCATION ${CPM_DOWNLOAD_LOCATION} ABSOLUTE)

set(_varn_cpm_digest "")
if(EXISTS ${CPM_DOWNLOAD_LOCATION})
    file(SHA256 ${CPM_DOWNLOAD_LOCATION} _varn_cpm_digest)
endif()

if(NOT _varn_cpm_digest STREQUAL CPM_DOWNLOAD_HASH)
    message(STATUS "Downloading \"CPM.cmake\" to \"${CPM_DOWNLOAD_LOCATION}\".")
    file(DOWNLOAD
        https://github.com/cpm-cmake/CPM.cmake/releases/download/v${CPM_DOWNLOAD_VERSION}/CPM.cmake
        ${CPM_DOWNLOAD_LOCATION}
        EXPECTED_HASH SHA256=${CPM_DOWNLOAD_HASH}
    )
endif()

include(${CPM_DOWNLOAD_LOCATION})
