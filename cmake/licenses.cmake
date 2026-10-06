# The licenses of what Varn links. Each library names its license next to its declaration with `varn_license`, whose text comes from the source that the build compiles, so the notices always follow the pinned versions.
# The installs of the shared library and of the executable carry the texts, and a project that includes Varn reads the global property `VARN_LICENSES`, the list of the ids, with the name, the SPDX expression, the file of the text, the targets and the packages of each one in `VARN_LICENSE_NAME_<id>`, `VARN_LICENSE_SPDX_<id>`, `VARN_LICENSE_FILE_<id>`, `VARN_LICENSE_TARGETS_<id>` and `VARN_LICENSE_PACKAGES_<id>`.

set(VARN_LICENSES_DIR "${CMAKE_CURRENT_BINARY_DIR}/varn-licenses")

# Names the license `id` of the library `NAME`, with its SPDX expression, the files that hold its text, the targets that carry its code into a program and the packages of CPM it covers, those that only hold its build scripts included.
# A license that stands in the comment of a source file takes `SECTION`, with that file, the first words of the license and its last ones.
function(varn_license id)
    cmake_parse_arguments(PARSE_ARGV 1 license "" "NAME;SPDX" "SECTION;FILES;TARGETS;PACKAGES")
    if(NOT license_NAME OR NOT license_SPDX OR NOT (license_FILES OR license_SECTION))
        message(FATAL_ERROR "The license \"${id}\" lacks its name, its SPDX expression or its text. Pass NAME, SPDX and FILES or SECTION to \"varn_license\".")
    endif()

    set(texts "")
    if(license_SECTION)
        list(POP_FRONT license_SECTION file first last)
        varn_read_license(text "${license_NAME}" "${file}")
        varn_license_section(text "${text}" "${first}" "${last}" "${file}")
        string(APPEND texts "${text}\n")
    endif()
    foreach(file IN LISTS license_FILES)
        varn_read_license(text "${license_NAME}" "${file}")
        if(texts)
            string(APPEND texts "\n----------------------------------------\n\n")
        endif()
        string(APPEND texts "${text}\n")
    endforeach()

    set(output "${VARN_LICENSES_DIR}/${id}.txt")
    file(CONFIGURE OUTPUT "${output}" CONTENT "@texts@" @ONLY NEWLINE_STYLE UNIX)

    set_property(GLOBAL APPEND PROPERTY VARN_LICENSES "${id}")
    set_property(GLOBAL PROPERTY "VARN_LICENSE_NAME_${id}" "${license_NAME}")
    set_property(GLOBAL PROPERTY "VARN_LICENSE_SPDX_${id}" "${license_SPDX}")
    set_property(GLOBAL PROPERTY "VARN_LICENSE_FILE_${id}" "${output}")
    set_property(GLOBAL PROPERTY "VARN_LICENSE_TARGETS_${id}" "${license_TARGETS}")
    set_property(GLOBAL PROPERTY "VARN_LICENSE_PACKAGES_${id}" "${license_PACKAGES}")
endfunction()

# Reads a license file of the source of a library, which stops the configuration when it is missing.
function(varn_read_license output name file)
    if(NOT EXISTS "${file}")
        message(FATAL_ERROR "${name} has no license file \"${file}\". Name the file of its source that holds its license in \"varn_license\".")
    endif()
    file(READ "${file}" text)
    string(REPLACE "\r\n" "\n" text "${text}")
    string(STRIP "${text}" text)
    set(${output} "${text}" PARENT_SCOPE)
endfunction()

# Takes the license out of the comment of a source file, from its first words to its last ones, without the marks of the comment.
function(varn_license_section output text first last file)
    string(FIND "${text}" "${first}" start)
    if(start LESS 0)
        message(FATAL_ERROR "The file \"${file}\" holds no license that starts with \"${first}\".")
    endif()
    string(SUBSTRING "${text}" ${start} -1 text)

    string(FIND "${text}" "${last}" end)
    if(end LESS 0)
        message(FATAL_ERROR "The license of the file \"${file}\" never reaches \"${last}\".")
    endif()
    string(LENGTH "${last}" length)
    math(EXPR end "${end} + ${length}")
    string(SUBSTRING "${text}" 0 ${end} text)

    string(REGEX REPLACE "^\\* " "" text "${text}")
    string(REGEX REPLACE "\n[ \t]*(\\*|//)[ \t]?" "\n" text "${text}")
    set(${output} "${text}" PARENT_SCOPE)
endfunction()

# Installs the text of every license with an install component, in the folder where the systems look for the notices of a package.
function(varn_install_licenses component)
    get_property(ids GLOBAL PROPERTY VARN_LICENSES)
    foreach(id IN LISTS ids)
        get_property(file GLOBAL PROPERTY "VARN_LICENSE_FILE_${id}")
        install(FILES "${file}" DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/varn" COMPONENT ${component})
    endforeach()
endfunction()
