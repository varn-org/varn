# Checks that a project that loads CPM itself configures Varn without the network: Varn takes the CPM of the project, every recipe of its dependencies takes it too, and every source comes from the source cache.
# Run it offline after a configure of Varn filled the source cache, with every proxy variable naming a port where nothing listens, and with a trace, which must hold no call of `file(DOWNLOAD)`, since a recipe that ignores a failed download passes offline.
#
#   https_proxy=http://127.0.0.1:9 http_proxy=http://127.0.0.1:9 cmake -S tests/cmake/parent-cpm -B build/parent-cpm --trace-expand --trace-redirect=build/parent-cpm-trace.txt
#   grep "):  file(DOWNLOAD " build/parent-cpm-trace.txt
cmake_minimum_required(VERSION 3.26)
project(varn-parent-cpm-test C CXX)

set(varn_root "${CMAKE_CURRENT_LIST_DIR}/../../..")
file(STRINGS "${varn_root}/cmake/cpm/cpm-downloader.cmake" cpm_version REGEX "^set\\(CPM_DOWNLOAD_VERSION ")
string(REGEX REPLACE "^set\\(CPM_DOWNLOAD_VERSION ([^)]+)\\)$" "\\1" cpm_version "${cpm_version}")

file(TO_CMAKE_PATH "$ENV{CPM_SOURCE_CACHE}" cpm_cache)
set(cpm_file "${cpm_cache}/cpm/CPM_${cpm_version}.cmake")
if(NOT EXISTS "${cpm_file}")
    message(FATAL_ERROR "Configure Varn first with \"CPM_SOURCE_CACHE\" set, so the source cache holds CPM ${cpm_version} at \"${cpm_file}\".")
endif()
include("${cpm_file}")

add_subdirectory("${varn_root}" varn)
message(STATUS "Varn configured under the CPM ${CPM_VERSION} of its parent without the network.")
