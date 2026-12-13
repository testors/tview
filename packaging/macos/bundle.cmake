# Makes the installed TView.app self-contained, run by `cmake --install` (packaging/install.cmake):
# copies the libraries it links outside macOS (wxWidgets, libarchive, libheif, … from Homebrew or
# vcpkg) into Contents/Frameworks, points every reference at the copies and signs the bundle ad hoc.
# References by absolute path (Homebrew) are rewritten; @rpath ones (vcpkg) stay and find the copies
# through the app's run path. TVIEW_LIBRARY_DIRS, set by install.cmake, is where @rpath libraries are.
#   cmake --install build --prefix dist      ->  dist/TView.app
set(app "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/TView.app")
set(exe "${app}/Contents/MacOS/TView")
set(frameworks "${app}/Contents/Frameworks")
if(NOT EXISTS "${exe}")
    message(FATAL_ERROR "TView: ${exe} was not installed")
endif()
file(MAKE_DIRECTORY "${frameworks}")

file(GET_RUNTIME_DEPENDENCIES
    EXECUTABLES "${exe}"
    RESOLVED_DEPENDENCIES_VAR libraries
    UNRESOLVED_DEPENDENCIES_VAR missing
    DIRECTORIES ${TVIEW_LIBRARY_DIRS}
    PRE_EXCLUDE_REGEXES "^/usr/lib/" "^/System/"
    POST_EXCLUDE_REGEXES "^/usr/lib/" "^/System/")
if(missing)
    message(FATAL_ERROR "TView: libraries not found: ${missing}")
endif()

# One copy per library, named after its install id. References may use another name for the same
# file (libwx_baseu-3.3.dylib and libwx_baseu-3.3.4.0.0.dylib), so every alias maps to that copy.
set(binaries "${exe}")
set(names "")
file(REAL_PATH "${frameworks}" frameworksReal)
foreach(library IN LISTS libraries)
    file(REAL_PATH "${library}" real)
    execute_process(COMMAND otool -D "${real}" OUTPUT_VARIABLE id COMMAND_ERROR_IS_FATAL ANY)
    string(REGEX REPLACE "^[^\n]*:\n" "" id "${id}")
    string(STRIP "${id}" id)
    get_filename_component(name "${id}" NAME)
    if(NOT name)
        get_filename_component(name "${real}" NAME)
    endif()
    set("id_${name}" "${id}")
    foreach(alias "${library}" "${real}" "${id}")
        get_filename_component(alias "${alias}" NAME)
        set("alias_${alias}" "${name}")
    endforeach()
    if(name IN_LIST names)
        continue()
    endif()
    list(APPEND names "${name}")
    list(APPEND binaries "${frameworks}/${name}")
    # An executable left from an earlier install already points into the bundle.
    string(FIND "${real}" "${frameworksReal}/" inside)
    if(NOT inside EQUAL 0)
        file(COPY_FILE "${real}" "${frameworks}/${name}")
        file(CHMOD "${frameworks}/${name}" PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ)
    endif()
endforeach()
if(names MATCHES "x265")
    message(WARNING "TView: libx265 (GPL) is bundled because this libheif links it; "
                    "build libheif without the x265 encoder for a release.")
endif()

# Every reference to a bundled library goes through @executable_path; libraries get matching ids.
foreach(binary IN LISTS binaries)
    execute_process(COMMAND otool -L "${binary}" OUTPUT_VARIABLE listing COMMAND_ERROR_IS_FATAL ANY)
    string(REPLACE "\n" ";" lines "${listing}")
    set(arguments "")
    foreach(line IN LISTS lines)
        if(NOT line MATCHES "^[ \t]+(.+) \\(compatibility version")
            continue()
        endif()
        set(reference "${CMAKE_MATCH_1}")
        if(reference MATCHES "^(/usr/lib/|/System/|@executable_path/|@rpath/)")
            continue()
        endif()
        get_filename_component(name "${reference}" NAME)
        if(DEFINED "alias_${name}")
            list(APPEND arguments -change "${reference}" "@executable_path/../Frameworks/${alias_${name}}")
        endif()
    endforeach()
    get_filename_component(name "${binary}" NAME)
    if(NOT binary STREQUAL exe AND NOT "${id_${name}}" MATCHES "^@rpath/")
        list(APPEND arguments -id "@executable_path/../Frameworks/${name}")
    endif()
    if(arguments)
        execute_process(COMMAND install_name_tool ${arguments} "${binary}" ERROR_VARIABLE errors COMMAND_ERROR_IS_FATAL ANY)
    endif()
endforeach()

# Changed binaries lose their signature; Apple silicon runs none without one.
foreach(name IN LISTS names)
    execute_process(COMMAND codesign --force --sign - "${frameworks}/${name}" OUTPUT_QUIET ERROR_QUIET COMMAND_ERROR_IS_FATAL ANY)
endforeach()
execute_process(COMMAND codesign --force --sign - "${app}" OUTPUT_QUIET ERROR_QUIET COMMAND_ERROR_IS_FATAL ANY)

# Nothing may still point outside the bundle and macOS, and every @rpath library is in the bundle.
foreach(binary IN LISTS binaries)
    execute_process(COMMAND otool -L "${binary}" OUTPUT_VARIABLE listing)
    string(REGEX MATCHALL "\n[ \t]+[/@][^ \t]+" references "${listing}")
    foreach(reference IN LISTS references)
        string(STRIP "${reference}" reference)
        if(reference MATCHES "^@rpath/(.+)$")
            if(NOT EXISTS "${frameworks}/${CMAKE_MATCH_1}")
                message(FATAL_ERROR "TView: ${binary} links ${reference}, which is not in the bundle")
            endif()
        elseif(NOT reference MATCHES "^(/usr/lib/|/System/|@executable_path/)")
            message(FATAL_ERROR "TView: ${binary} still links ${reference}")
        endif()
    endforeach()
endforeach()
list(LENGTH names count)
message(STATUS "TView: bundled ${count} libraries into ${frameworks}")
