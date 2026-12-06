# Ooidget's libraries static - the default: each program builds them into itself - or shared (OOIDGET_SHARED, Linux for
# now): libooidget-core.so.0 and libooidget-ui.so.0, the one copy a set of applications, built together
# into one image, share (installed as Ooidget.framework). Included by ooidget-core and ooidget-native, each of which builds its
# libraries as components of its one shared library:
#
#   add_library(<component> ${OOIDGET_LIBRARY_KIND} ...)      STATIC, or OBJECT when shared (its code goes into the library)
#   ooidget_shared_library(<target> <name> <component>...)    the components' code as lib<name>.so.0 (Ooidget::<alias>)
#   ooidget_link_libraries(<target> <scope> <item>...)        a link to components: their shared library when shared
#   ooidget_install_headers(<subdir> <root> <glob>...)        a checkout's headers into the framework, as they lie in it
#   ooidget_install_package(<target> <part> <headers> <link>) the CMake package's part for a library (find_package(Ooidget))
#
# Exported: everything of Ooidget's own (its C++ API is every header - the canvas, widgets, host, core - and the Win32 /
# Direct2D stand-ins in the global namespace that apps call); kept inside: the static libraries linked in (QuickJS,
# HarfBuzz when fetched: --exclude-libs) and the vendored sources compiled into a component (nanovg, nanosvg: hidden).
# No ABI promise beyond one image: the applications and the framework are built together.
#
# Installed (cmake --install <build> --component Ooidget --prefix <dir>/Ooidget.framework: the component leaves out the
# fetched projects' own install rules), the framework laid out as macOS lays one out:
#   Versions/A/Libraries   libooidget-core.so.0, libooidget-ui.so.0 (and their .so links)
#   Versions/A/Headers     ooidget-core/, ooidget-native/, nlohmann-json/: each checkout's headers where they lie in it
#   Versions/A/Resources   CMake/: the package (OoidgetConfig.cmake; Ooidget::core, Ooidget::ui, Ooidget::shell)
#   Versions/Current -> A, and Libraries, Headers and Resources -> Versions/Current/...
# (The same file in ooidget-core, read by ooidget-native from OOIDGET_CORE_DIR: included by each, no include guard - it
# only sets variables in the including directory and defines functions.)
option(OOIDGET_SHARED "Ooidget's libraries shared (Linux): libooidget-core.so.0, libooidget-ui.so.0, installed as Ooidget.framework" OFF)
set(OOIDGET_LIBRARY_KIND STATIC)
if(OOIDGET_SHARED)
    if(NOT (UNIX AND NOT APPLE))
        message(FATAL_ERROR "OOIDGET_SHARED: Linux only for now (Windows and macOS build Ooidget statically)")
    endif()
    set(OOIDGET_LIBRARY_KIND OBJECT)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)   # (from the first component on - ooidget-native's canvas is made before its own)
endif()
set(OOIDGET_SOVERSION 0)   # (the ABI's: raised when an application built against the last framework could no longer run on it)
set(OOIDGET_FRAMEWORK_VERSION "Versions/A")
set(OOIDGET_PACKAGE_DIR "${OOIDGET_FRAMEWORK_VERSION}/Resources/CMake")
set(OOIDGET_PACKAGE_SOURCE "${CMAKE_CURRENT_LIST_DIR}")

# ooidget_shared_library(<target> <name> <component>...): the components (OBJECT libraries) linked into lib<name>.so.0, its
# alias Ooidget::<the name less its "ooidget-">; a program that names a component (ooidget_link_libraries) links it instead.
# Their usage requirements are its own, PUBLIC: a program linking it compiles as one linking them would.
function(ooidget_shared_library target name)
    foreach(component ${ARGN})
        get_target_property(kind ${component} TYPE)
        if(NOT kind STREQUAL "OBJECT_LIBRARY")
            message(FATAL_ERROR "ooidget_shared_library: ${component} is a ${kind}, not built with OOIDGET_LIBRARY_KIND")
        endif()
        set_property(TARGET ${component} PROPERTY OOIDGET_SHARED_LIBRARY ${target})
    endforeach()
    add_library(${target} SHARED)
    target_link_libraries(${target} PUBLIC ${ARGN})   # (OBJECT libraries linked directly: their code in this library alone)
    set_target_properties(${target} PROPERTIES OUTPUT_NAME ${name} VERSION ${OOIDGET_SOVERSION} SOVERSION ${OOIDGET_SOVERSION} INSTALL_RPATH "$ORIGIN")
    target_link_options(${target} PRIVATE "LINKER:--exclude-libs,ALL")   # (the static libraries' symbols kept inside it)
    string(REGEX REPLACE "^ooidget-" "" alias "${name}")
    add_library(Ooidget::${alias} ALIAS ${target})
    install(TARGETS ${target} LIBRARY DESTINATION "${OOIDGET_FRAMEWORK_VERSION}/Libraries" COMPONENT Ooidget)
endfunction()

# ooidget_link_libraries(<target> <scope> <item>...): target_link_libraries, each component of a shared library replaced by
# that library (static: the items as they are)
function(ooidget_link_libraries target scope)
    set(items "")
    foreach(item ${ARGN})
        if(TARGET ${item})
            get_target_property(library ${item} OOIDGET_SHARED_LIBRARY)
            if(library)
                set(item ${library})
            endif()
        endif()
        list(APPEND items ${item})
    endforeach()
    list(REMOVE_DUPLICATES items)
    target_link_libraries(${target} ${scope} ${items})
endfunction()

# ooidget_install_headers(<subdir> <root> <glob>...): the files the globs (relative to root) find, installed under
# Headers/<subdir> in the folders they lie in under root - so that a header's includes resolve as they do in the checkout
function(ooidget_install_headers subdir root)
    list(TRANSFORM ARGN PREPEND "${root}/" OUTPUT_VARIABLE globs)
    file(GLOB files RELATIVE "${root}" CONFIGURE_DEPENDS ${globs})
    foreach(file ${files})
        get_filename_component(dir "${file}" DIRECTORY)
        install(FILES "${root}/${file}" DESTINATION "${OOIDGET_FRAMEWORK_VERSION}/Headers/${subdir}/${dir}" COMPONENT Ooidget)
    endforeach()
endfunction()

# ooidget_install_package(<target> <part> <include dirs> <links>): Ooidget<part>Targets.cmake, the package's imported
# Ooidget::<alias> for the shared library <target> - its file in Libraries/, its include dirs (relative to Headers/), its
# compile definitions as the build's (its components' and theirs, transitively: nlohmann/json's are its ABI's too), and the
# imported targets it links (<links>). OoidgetConfig.cmake (ooidget-core's, installed with it) reads every part there is.
function(ooidget_install_package target part includes links)
    get_target_property(alias ${target} OUTPUT_NAME)
    string(REGEX REPLACE "^ooidget-" "" alias "${alias}")
    list(TRANSFORM includes PREPEND "\${_ooidget_root}/Headers/")
    set(content "# (made by ooidget_install_package: ${target}'s imported target)\n")
    string(APPEND content "if(TARGET Ooidget::${alias})\n    return()\nendif()\n")
    string(APPEND content "add_library(Ooidget::${alias} SHARED IMPORTED)\n")
    string(APPEND content "set_target_properties(Ooidget::${alias} PROPERTIES\n")
    string(APPEND content "    IMPORTED_LOCATION \"\${_ooidget_root}/Libraries/$<TARGET_FILE_NAME:${target}>\" IMPORTED_SONAME \"$<TARGET_SONAME_FILE_NAME:${target}>\"\n")
    string(APPEND content "    INTERFACE_INCLUDE_DIRECTORIES \"${includes}\"\n")
    string(APPEND content "    INTERFACE_COMPILE_DEFINITIONS \"$<REMOVE_DUPLICATES:$<TARGET_PROPERTY:${target},INTERFACE_COMPILE_DEFINITIONS>>\"\n")
    string(APPEND content "    INTERFACE_COMPILE_FEATURES cxx_std_20 INTERFACE_LINK_LIBRARIES \"${links}\")\n")
    file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/package/Ooidget${part}Targets.cmake" CONTENT "${content}")
    install(FILES "${CMAKE_BINARY_DIR}/package/Ooidget${part}Targets.cmake" DESTINATION "${OOIDGET_PACKAGE_DIR}" COMPONENT Ooidget)
endfunction()

# The framework's links (Versions/Current, and the top level's into it), made when it is installed
function(ooidget_install_framework_links)
    install(CODE "set(root \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
        file(CREATE_LINK A \"\${root}/Versions/Current\" SYMBOLIC)
        foreach(dir Libraries Headers Resources)
            file(CREATE_LINK \"Versions/Current/\${dir}\" \"\${root}/\${dir}\" SYMBOLIC)
        endforeach()" COMPONENT Ooidget)
endfunction()
