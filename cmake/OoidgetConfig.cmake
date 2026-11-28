# Ooidget.framework's CMake package (installed in its Resources/CMake by an OOIDGET_SHARED build): find_package(Ooidget
# CONFIG REQUIRED PATHS <dir>/Ooidget.framework/Resources/CMake), then link
#   Ooidget::core    the core, glyph ink and plugins' loader (ooidget-core: libooidget-core.so.0)
#   Ooidget::ui      the canvas, widgets, component host, kit and win32ui (ooidget-native: libooidget-ui.so.0), with the core
#   Ooidget::shell   an app's Win32 shell: Ooidget::ui and its main() (compat/win32main.cpp, compiled into the app)
# and ooidget_ui_resources(<target> <file.rc>) builds an app's resources in. Each part is there when its checkout was
# installed (ooidget-native's build installs both).
get_filename_component(_ooidget_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)   # (Versions/A, or the framework's links)
foreach(_ooidget_part Core Ui)
    include("${CMAKE_CURRENT_LIST_DIR}/Ooidget${_ooidget_part}Targets.cmake" OPTIONAL)
endforeach()
if(TARGET Ooidget::ui AND NOT TARGET Ooidget::shell)
    add_library(Ooidget::shell INTERFACE IMPORTED)
    set_target_properties(Ooidget::shell PROPERTIES INTERFACE_LINK_LIBRARIES Ooidget::ui
        INTERFACE_SOURCES "${_ooidget_root}/Headers/ooidget-native/compat/win32main.cpp")
    include("${CMAKE_CURRENT_LIST_DIR}/OoidgetResources.cmake")
endif()
set(Ooidget_FRAMEWORK "${_ooidget_root}")
unset(_ooidget_part)
unset(_ooidget_root)
