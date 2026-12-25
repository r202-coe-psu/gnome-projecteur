cmake_minimum_required(VERSION 3.25)

# Set the default build type to release
if( NOT CMAKE_BUILD_TYPE )
  message(STATUS "Setting build type to 'Release' as none was specified.")
  set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Choose the type of build." FORCE)
endif()

set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS "Debug" "Release" "MinSizeRel" "RelWithDebInfo")

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" PROJECTEUR_RELEASE_VERSION
     LIMIT_COUNT 1 REGEX "^[0-9]+\\.[0-9]+\\.[0-9]+$")
if(NOT PROJECTEUR_RELEASE_VERSION)
  message(FATAL_ERROR "VERSION must contain one semantic version such as 1.0.0")
endif()

project(Projecteur VERSION "${PROJECTEUR_RELEASE_VERSION}" LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(GNUInstallDirs)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake/modules")
include(GitVersion)

set(PROJECTEUR_APPLICATION_ID "org.projecteur.Projecteur")
set(PROJECTEUR_EXTENSION_UUID "projecteur@gbin.github.com")
set(GETTEXT_PACKAGE "projecteur")

# Dependencies
#---------------------------------------------------------------------------------------------------
find_package(PkgConfig REQUIRED)
pkg_check_modules(GIOMM REQUIRED IMPORTED_TARGET giomm-2.68>=2.78 sigc++-3.0>=3.6)
pkg_check_modules(GTKMM REQUIRED IMPORTED_TARGET gtkmm-4.0>=4.14)
pkg_check_modules(ADWAITA REQUIRED IMPORTED_TARGET libadwaita-1>=1.6)
find_program(GLIB_COMPILE_RESOURCES glib-compile-resources REQUIRED)
find_program(GLIB_COMPILE_SCHEMAS glib-compile-schemas REQUIRED)
find_program(MSGFMT_EXECUTABLE msgfmt)

option(WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
set(PROJECTEUR_WARNINGS -Wall -Wextra -Wpedantic -Wshadow=local -Wnon-virtual-dtor
                        -Wold-style-cast -Wcast-align -Woverloaded-virtual -Wnull-dereference)
if(WARNINGS_AS_ERRORS)
  list(APPEND PROJECTEUR_WARNINGS -Werror)
endif()

# Supported extra devices (devices.conf) -> generated source + udev rules
#---------------------------------------------------------------------------------------------------
set(idRegex "0x([0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F])")
set(lineRegex "^[ \t]*${idRegex}[ \t]*,[ \t]*${idRegex}[ \t]*,[ \t]*(usb|bt)[ \t]*,[ \t]*(.*)[ \t]*")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/devices.conf" CONFLINES REGEX "${lineRegex}")
foreach(line ${CONFLINES})
  if(line MATCHES "${lineRegex}")
    set(vendorId "${CMAKE_MATCH_1}")
    set(productId "${CMAKE_MATCH_2}")

    if("${CMAKE_MATCH_3}" STREQUAL "usb")
      string(APPEND EXTRA_USB_UDEV_RULES "\n## Extra-Device: ${CMAKE_MATCH_4}")
      string(APPEND EXTRA_USB_UDEV_RULES "\nSUBSYSTEMS==\"usb\", ATTRS{idVendor}==\"${vendorId}\"")
      string(APPEND EXTRA_USB_UDEV_RULES ", ATTRS{idProduct}==\"${productId}\", MODE=\"0660\", TAG+=\"uaccess\"")
      string(APPEND SUPPORTED_EXTRA_DEVICES "\n    {0x${vendorId}, 0x${productId}, false, \"${CMAKE_MATCH_4}\"}, // ${CMAKE_MATCH_4}")
    elseif("${CMAKE_MATCH_3}" STREQUAL "bt")
      string(APPEND SUPPORTED_EXTRA_DEVICES "\n    {0x${vendorId}, 0x${productId}, true, \"${CMAKE_MATCH_4}\"}, // ${CMAKE_MATCH_4}")
      if("${vendorId}" MATCHES "0*([0-9a-fA-F]+)")
        set(vendorId "${CMAKE_MATCH_1}")
      endif()
      if("${productId}" MATCHES "0*([0-9a-fA-F]+)")
        set(productId "${CMAKE_MATCH_1}")
      endif()
      string(APPEND EXTRA_BLUETOOTH_UDEV_RULES "\n## Extra-Device: ${CMAKE_MATCH_4}")
      string(APPEND EXTRA_BLUETOOTH_UDEV_RULES "\nSUBSYSTEMS==\"input\", ")
      string(APPEND EXTRA_BLUETOOTH_UDEV_RULES "ENV{LIBINPUT_DEVICE_GROUP}=\"5/${vendorId}/${productId}*\", ")
      string(APPEND EXTRA_BLUETOOTH_UDEV_RULES "MODE=\"0660\", TAG+=\"uaccess\"")
    endif()
  endif()
endforeach()
configure_file("src/extra-devices.cc.in" "src/extra-devices.cc" @ONLY)

# projecteur-core: devices, HID++, input mapping, settings, timer (GLib/giomm only, no GTK)
#---------------------------------------------------------------------------------------------------
add_library(projecteur-core STATIC
  src/asynchronous.h           src/device-defs.h
  src/log.h                    src/timer.h
  src/unique-fd.h              src/enum-helper.h
  src/i18n.h
  src/device.cc                src/device.h
  src/device-command-helper.cc src/device-command-helper.h
  src/device-hidpp.cc          src/device-hidpp.h
  src/device-key-lookup.cc     src/device-key-lookup.h
  src/deviceinput.cc           src/deviceinput.h
  src/devicescan.cc            src/devicescan.h
  src/hidpp.cc                 src/hidpp.h
  src/presentationtimer.cc     src/presentationtimer.h
  src/settings.cc              src/settings.h
  src/spotlight.cc             src/spotlight.h
  src/virtualdevice.cc         src/virtualdevice.h
  "${CMAKE_CURRENT_BINARY_DIR}/src/extra-devices.cc"
)
target_include_directories(projecteur-core PUBLIC src "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(projecteur-core PUBLIC PkgConfig::GIOMM)
target_compile_options(projecteur-core PRIVATE ${PROJECTEUR_WARNINGS})
target_compile_definitions(projecteur-core PUBLIC GETTEXT_PACKAGE="${GETTEXT_PACKAGE}")

# projecteur: the application (GTK 4 / libadwaita preferences, D-Bus service, notifications)
#---------------------------------------------------------------------------------------------------
set(PROJECTEUR_RESOURCE_XML "${CMAKE_CURRENT_SOURCE_DIR}/data/projecteur.gresource.xml")
set(PROJECTEUR_RESOURCE_C "${CMAKE_CURRENT_BINARY_DIR}/projecteur-resources.c")
execute_process(
  COMMAND ${GLIB_COMPILE_RESOURCES} --generate-dependencies
          --sourcedir "${CMAKE_CURRENT_SOURCE_DIR}/data" "${PROJECTEUR_RESOURCE_XML}"
  OUTPUT_VARIABLE PROJECTEUR_RESOURCE_DEPS OUTPUT_STRIP_TRAILING_WHITESPACE)
string(REPLACE "\n" ";" PROJECTEUR_RESOURCE_DEPS "${PROJECTEUR_RESOURCE_DEPS}")
add_custom_command(
  OUTPUT "${PROJECTEUR_RESOURCE_C}"
  COMMAND ${GLIB_COMPILE_RESOURCES} --generate-source --target "${PROJECTEUR_RESOURCE_C}"
          --sourcedir "${CMAKE_CURRENT_SOURCE_DIR}/data" "${PROJECTEUR_RESOURCE_XML}"
  DEPENDS "${PROJECTEUR_RESOURCE_XML}" ${PROJECTEUR_RESOURCE_DEPS}
  COMMENT "Compiling GResources")

# Preferences UI sources (src/ui/)
set(PROJECTEUR_UI_SOURCES
  src/ui/devicespage.cc        src/ui/devicespage.h
  src/ui/inputmappingeditor.cc src/ui/inputmappingeditor.h
  src/ui/preferenceswindow.cc  src/ui/preferenceswindow.h
  src/ui/settingsbinding.cc    src/ui/settingsbinding.h
  src/ui/shortcutdialog.cc     src/ui/shortcutdialog.h
)

add_executable(projecteur
  src/main.cc
  src/application.cc           src/application.h
  src/commandline.cc           src/commandline.h
  src/dbuscontrol.cc           src/dbuscontrol.h
  ${PROJECTEUR_UI_SOURCES}
  "${PROJECTEUR_RESOURCE_C}"
)
set_source_files_properties("${PROJECTEUR_RESOURCE_C}" PROPERTIES SKIP_LINTING ON)
target_link_libraries(projecteur PRIVATE projecteur-core PkgConfig::GTKMM PkgConfig::ADWAITA)
target_compile_options(projecteur PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:${PROJECTEUR_WARNINGS}>)
target_compile_definitions(projecteur PRIVATE
  PROJECTEUR_APPLICATION_ID="${PROJECTEUR_APPLICATION_ID}"
  PROJECTEUR_EXTENSION_UUID="${PROJECTEUR_EXTENSION_UUID}"
  PROJECTEUR_LOCALEDIR="${CMAKE_INSTALL_FULL_LOCALEDIR}"
  CXX_COMPILER_ID=${CMAKE_CXX_COMPILER_ID} CXX_COMPILER_VERSION=${CMAKE_CXX_COMPILER_VERSION})

# Set version project properties for builds not from a git repository (e.g. created with git archive)
set_target_properties(projecteur PROPERTIES
  VERSION_MAJOR "${PROJECT_VERSION_MAJOR}"
  VERSION_MINOR "${PROJECT_VERSION_MINOR}"
  VERSION_PATCH "${PROJECT_VERSION_PATCH}"
  # Source archives do not contain .git. They must still report the release version.
  VERSION_TYPE release
  VERSION_DISTANCE_OFFSET 0
)
add_version_info(projecteur "${CMAKE_CURRENT_SOURCE_DIR}")

# Create files containing generated version strings, helping package maintainers
get_target_property(PROJECTEUR_VERSION_STRING projecteur VERSION_STRING_FULL)
# Arch Linux = PKGBUILD/makepkg: '-' is not allowed in version number
string(REPLACE "-" "" PROJECTEUR_VERSION_STRING_ARCHLINUX "${PROJECTEUR_VERSION_STRING}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/version-string" "${PROJECTEUR_VERSION_STRING}")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/version-string.archlinux" "${PROJECTEUR_VERSION_STRING_ARCHLINUX}")

# GSettings schema, compiled into the build dir so the uninstalled binary can run with
#   GSETTINGS_SCHEMA_DIR=<build>/data ./projecteur
#---------------------------------------------------------------------------------------------------
set(PROJECTEUR_SCHEMA "${CMAKE_CURRENT_SOURCE_DIR}/data/${PROJECTEUR_APPLICATION_ID}.gschema.xml")
add_custom_command(
  OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/data/gschemas.compiled"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/data"
  COMMAND ${CMAKE_COMMAND} -E copy "${PROJECTEUR_SCHEMA}" "${CMAKE_CURRENT_BINARY_DIR}/data/"
  COMMAND ${GLIB_COMPILE_SCHEMAS} --strict "${CMAKE_CURRENT_BINARY_DIR}/data"
  DEPENDS "${PROJECTEUR_SCHEMA}"
  COMMENT "Compiling GSettings schema")
add_custom_target(gsettings-schema ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/data/gschemas.compiled")

# Translations (gettext)
#---------------------------------------------------------------------------------------------------
file(GLOB PROJECTEUR_PO_FILES "${CMAKE_CURRENT_SOURCE_DIR}/po/*.po")
if(MSGFMT_EXECUTABLE AND PROJECTEUR_PO_FILES)
  foreach(po_file ${PROJECTEUR_PO_FILES})
    get_filename_component(lang "${po_file}" NAME_WE)
    set(mo_file "${CMAKE_CURRENT_BINARY_DIR}/locale/${lang}/LC_MESSAGES/${GETTEXT_PACKAGE}.mo")
    add_custom_command(OUTPUT "${mo_file}"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/locale/${lang}/LC_MESSAGES"
      COMMAND ${MSGFMT_EXECUTABLE} -o "${mo_file}" "${po_file}"
      DEPENDS "${po_file}")
    list(APPEND PROJECTEUR_MO_FILES "${mo_file}")
    install(FILES "${mo_file}" DESTINATION "${CMAKE_INSTALL_LOCALEDIR}/${lang}/LC_MESSAGES")
  endforeach()
  add_custom_target(translations ALL DEPENDS ${PROJECTEUR_MO_FILES})
endif()

# Add target with non-source files for convenience when using IDEs
add_custom_target(non-sources SOURCES README.md CONTRIBUTING.md LICENSE.md
                                      doc/CHANGELOG.md doc/USER-GUIDE.md
                                      doc/TROUBLESHOOTING.md devices.conf
                                      src/extra-devices.cc.in
                                      data/org.projecteur.Projecteur.gschema.xml
                                      data/org.projecteur.Projecteur.xml
                                      55-projecteur.rules.in
                                      cmake/templates/projecteur.desktop.in)

# Install
#---------------------------------------------------------------------------------------------------
# Set default directory permissions, avoids some lintian 'non-standard-dir-perm' errors for deb packages.
set(CMAKE_INSTALL_DEFAULT_DIRECTORY_PERMISSIONS
  OWNER_READ OWNER_WRITE OWNER_EXECUTE
  GROUP_READ GROUP_EXECUTE
  WORLD_READ WORLD_EXECUTE
)

install(TARGETS projecteur DESTINATION ${CMAKE_INSTALL_BINDIR})
set(PROJECTEUR_INSTALL_PATH "${CMAKE_INSTALL_FULL_BINDIR}/projecteur") # used in templates

# Use udev.pc pkg-config file to set the dir path
if (NOT CMAKE_INSTALL_UDEVRULESDIR)
  set (UDEVDIR /lib/udev)
  find_package(PkgConfig)
  if(PKG_CONFIG_FOUND)
    pkg_check_modules(PKGCONFIG_UDEV udev)
    if(PKGCONFIG_UDEV_FOUND)
      execute_process(
        COMMAND ${PKG_CONFIG_EXECUTABLE} --variable=udevdir udev
        OUTPUT_VARIABLE PKGCONFIG_UDEVDIR
        OUTPUT_STRIP_TRAILING_WHITESPACE
      )
      if(PKGCONFIG_UDEVDIR)
        file(TO_CMAKE_PATH "${PKGCONFIG_UDEVDIR}" UDEVDIR)
      endif(PKGCONFIG_UDEVDIR)
    endif(PKGCONFIG_UDEV_FOUND)
  endif(PKG_CONFIG_FOUND)
endif(NOT CMAKE_INSTALL_UDEVRULESDIR)
set (CMAKE_INSTALL_UDEVDIR ${UDEVDIR} CACHE PATH "Udev base dir.")
mark_as_advanced(CMAKE_INSTALL_UDEVDIR)
set (CMAKE_INSTALL_UDEVRULESDIR ${UDEVDIR}/rules.d CACHE PATH "Where to install udev rules")
mark_as_advanced(CMAKE_INSTALL_UDEVRULESDIR)

# Configure and install files
set(OUTDIR "${CMAKE_CURRENT_BINARY_DIR}")
set(TMPLDIR "${CMAKE_CURRENT_SOURCE_DIR}/cmake/templates")

# Read devices.conf file
set(idRegex "0x([0-9a-fA-F][0-9a-fA-F][0-9a-fA-F][0-9a-fA-F])")
set(lineRegex "^[ \t]*${idRegex}[ \t]*,[ \t]*${idRegex}[ \t]*,[ \t]*(usb|bt)[ \t]*,[ \t]*(.*)[ \t]*")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/devices.conf" CONFLINES REGEX "${lineRegex}")
foreach(line ${CONFLINES})
  #message(STATUS "## ${line}")
  if(line MATCHES "${lineRegex}")
    # message(STATUS "vendorId: ${CMAKE_MATCH_1}, productId: ${CMAKE_MATCH_2}, ${CMAKE_MATCH_3}, '${CMAKE_MATCH_4}'")
    set(vendorId "${CMAKE_MATCH_1}")
    set(productId "${CMAKE_MATCH_2}")

    if("${CMAKE_MATCH_3}" STREQUAL "usb")
      string(APPEND EXTRA_USB_UDEV_RULES "\n## Extra-Device: ${CMAKE_MATCH_4}")
      string(APPEND EXTRA_USB_UDEV_RULES "\nSUBSYSTEMS==\"usb\", ATTRS{idVendor}==\"${vendorId}\"")
      string(APPEND EXTRA_USB_UDEV_RULES ", ATTRS{idProduct}==\"${productId}\", MODE=\"0660\", TAG+=\"uaccess\"")
      string(APPEND SUPPORTED_EXTRA_DEVICES "\n    {0x${vendorId}, 0x${productId}, false, \"${CMAKE_MATCH_4}\"}, // ${CMAKE_MATCH_4}")
    elseif("${CMAKE_MATCH_3}" STREQUAL "bt")
      string(APPEND SUPPORTED_EXTRA_DEVICES "\n    {0x${vendorId}, 0x${productId}, true, \"${CMAKE_MATCH_4}\"}, // ${CMAKE_MATCH_4}")
      if("${vendorId}" MATCHES "0*([0-9a-fA-F]+)")
        set(vendorId "${CMAKE_MATCH_1}")
      endif()
      if("${productId}" MATCHES "0*([0-9a-fA-F]+)")
        set(productId "${CMAKE_MATCH_1}")
      endif()
      string(APPEND EXTRA_BLUETOOTH_UDEV_RULES "\n## Extra-Device: ${CMAKE_MATCH_4}")
      string(APPEND EXTRA_BLUETOOTH_UDEV_RULES "\nSUBSYSTEMS==\"input\", ")
      string(APPEND EXTRA_BLUETOOTH_UDEV_RULES "ENV{LIBINPUT_DEVICE_GROUP}=\"5/${vendorId}/${productId}*\", ")
      string(APPEND EXTRA_BLUETOOTH_UDEV_RULES "MODE=\"0660\", TAG+=\"uaccess\"")
    endif()
  endif()
endforeach()


configure_file("55-projecteur.rules.in" "55-projecteur.rules" @ONLY)
configure_file("55-projecteur.rules.in" "55-projecteur.rules" @ONLY)
install(FILES "${OUTDIR}/55-projecteur.rules" DESTINATION ${CMAKE_INSTALL_UDEVRULESDIR}/)

install(FILES icons/projecteur-tray.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps/
        RENAME ${PROJECTEUR_APPLICATION_ID}.svg)
install(FILES icons/projecteur-tray.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps/
        RENAME projecteur.svg)
install(FILES "${PROJECTEUR_SCHEMA}" DESTINATION ${CMAKE_INSTALL_DATADIR}/glib-2.0/schemas)

# For direct installs (not package builds with DESTDIR), compile the GSettings schemas and refresh
# the icon cache, like distribution package triggers do.
install(CODE "
  if(\"\$ENV{DESTDIR}\" STREQUAL \"\")
    set(_datadir \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_DATADIR}\")
    message(STATUS \"Compiling GSettings schemas in \${_datadir}/glib-2.0/schemas\")
    execute_process(COMMAND ${GLIB_COMPILE_SCHEMAS} \"\${_datadir}/glib-2.0/schemas\")
    find_program(GTK_UPDATE_ICON_CACHE NAMES gtk4-update-icon-cache gtk-update-icon-cache)
    if(GTK_UPDATE_ICON_CACHE)
      execute_process(COMMAND \${GTK_UPDATE_ICON_CACHE} -q -t -f \"\${_datadir}/icons/hicolor\")
    endif()
  endif()
")
install(FILES data/org.projecteur.Projecteur.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/interfaces)

# Set variables for file configurations
get_target_property(VERSION_STRING projecteur VERSION_STRING)
get_target_property(VERSION_DATE_MONTH_YEAR projecteur VERSION_DATE_MONTH_YEAR)
set(HOMEPAGE "https://github.com/gbin/Projecteur")

configure_file("${TMPLDIR}/projecteur.desktop.in"
               "${PROJECTEUR_APPLICATION_ID}.desktop" @ONLY)
install(FILES "${OUTDIR}/${PROJECTEUR_APPLICATION_ID}.desktop"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications/)
configure_file("${TMPLDIR}/projecteur.service.in"
               "${PROJECTEUR_APPLICATION_ID}.service" @ONLY)
install(FILES "${OUTDIR}/${PROJECTEUR_APPLICATION_ID}.service"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/services/)

# GNOME Shell extension: spotlight overlay, live zoom and panel menu
#---------------------------------------------------------------------------------------------------
option(INSTALL_GNOME_SHELL_EXTENSION "Install the Projecteur GNOME Shell extension" ON)
if(INSTALL_GNOME_SHELL_EXTENSION)
  set(EXTENSION_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/gnome-shell-extension")
  configure_file("${EXTENSION_SRC_DIR}/metadata.json.in"
                 "${OUTDIR}/gnome-shell-extension/metadata.json" @ONLY)
  install(DIRECTORY "${EXTENSION_SRC_DIR}/"
          DESTINATION ${CMAKE_INSTALL_DATADIR}/gnome-shell/extensions/${PROJECTEUR_EXTENSION_UUID}
          PATTERN "metadata.json.in" EXCLUDE
          PATTERN "*.md" EXCLUDE)
  install(FILES "${OUTDIR}/gnome-shell-extension/metadata.json"
          DESTINATION ${CMAKE_INSTALL_DATADIR}/gnome-shell/extensions/${PROJECTEUR_EXTENSION_UUID})
endif()

# Configure man page and gzip it.
option(COMPRESS_MAN_PAGE "Compress the man page" ON)
configure_file("${TMPLDIR}/projecteur.1" "${OUTDIR}/projecteur.1" @ONLY)

if(COMPRESS_MAN_PAGE)
  find_program(GZIP_EXECUTABLE gzip)
  add_custom_command(
    OUTPUT ${OUTDIR}/projecteur.1.gz
    COMMAND ${GZIP_EXECUTABLE} -9f -n "${OUTDIR}/projecteur.1"
    WORKING_DIRECTORY ${OUTDIR}
  )
  add_custom_target(gzip-manpage ALL DEPENDS "${OUTDIR}/projecteur.1.gz")
  install(FILES "${OUTDIR}/projecteur.1.gz" DESTINATION ${CMAKE_INSTALL_MANDIR}/man1/)
else()
  install(FILES "${OUTDIR}/projecteur.1" DESTINATION ${CMAKE_INSTALL_MANDIR}/man1/)
endif()

configure_file("${TMPLDIR}/projecteur.metainfo.xml"
               "${PROJECTEUR_APPLICATION_ID}.metainfo.xml" @ONLY)
install(FILES "${OUTDIR}/${PROJECTEUR_APPLICATION_ID}.metainfo.xml"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo/)

configure_file("${TMPLDIR}/projecteur.bash-completion" "projecteur.bash-completion" @ONLY)
install(FILES "${OUTDIR}/projecteur.bash-completion"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/bash-completion/completions/
        RENAME projecteur)

configure_file("${TMPLDIR}/preinst.in" "pkg/scripts/preinst" @ONLY)
configure_file("${TMPLDIR}/postinst.in" "pkg/scripts/postinst" @ONLY)

# --- Linux packaging ---
include(LinuxPackaging)

option(PACKAGE_TARGETS "Create packaging build targets" ON)

if(PACKAGE_TARGETS)
  # Add 'source-archive' target
  add_source_archive_target(projecteur)

  # Add 'dist-package' target: Creates a deb/rpm/tgz package depending on the current Linux distribution
  add_dist_package_target(
    PROJECT "${CMAKE_PROJECT_NAME}"
    TARGET projecteur
    DESCRIPTION_BRIEF "GNOME spotlight overlay for Logitech Spotlight and other presenters."
    DESCRIPTION_FULL
"Projecteur is a virtual laser pointer for use with inertial pointers such as
 the Logitech Spotlight. Projecteur can show a colored dot, a highlighted
 circle or a zoom effect to act as a pointer. The location of the pointer
 moves in response to moving the handheld pointer device. The effect is much
 like that of a traditional laser pointer, except that it is captured by
 recording software and works across multiple screens."
    CONTACT "Jahn Fuchs <projecteur@jahn.textmo.de>"
    HOMEPAGE "${HOMEPAGE}"
    DEBIAN_SECTION "utils"
    # PREINST_SCRIPT "${OUTDIR}/pkg/scripts/preinst"
    POSTINST_SCRIPT "${OUTDIR}/pkg/scripts/postinst"
  )
  add_dependencies(dist-package projecteur)
  if(TARGET gzip-manpage)
    add_dependencies(dist-package gzip-manpage)
  endif()

  # Additional files for debian packages, adhering to some debian rules,
  # see https://manpages.debian.org/buster/lintian/lintian.1.en.html
  if ("${PKG_TYPE}" STREQUAL "DEB")
    # TODO Lintian expects the the copyright file in /usr/share/doc/projecteur
    #      This clashes with the default CMAKE_INSTALL_PREFIX /usr/local
    #      Need to check if this would clash with packages from the debian/ubuntu repos.
    #configure_file("${TMPLDIR}/copyright.in" "pkg/copyright" @ONLY)
    #install(FILES "${OUTDIR}/pkg/copyright" DESTINATION /usr/share/doc/projecteur/)

    ## -- prevent additional lintian warnings 'non-standard-dir-perm' for the cmake install prefix
    set(DIR_TO_INSTALL "${CMAKE_INSTALL_PREFIX}")
    while(NOT "${DIR_TO_INSTALL}" STREQUAL "/" AND NOT "${DIR_TO_INSTALL}" STREQUAL "")
      install(DIRECTORY DESTINATION "${DIR_TO_INSTALL}")
      get_filename_component(DIR_TO_INSTALL "${DIR_TO_INSTALL}" PATH)
    endwhile()
  endif()
endif()

option(ENABLE_IWYU "Enable Include-What-You-Use" OFF)
find_program(iwyu_path NAMES include-what-you-use iwyu)
if(ENABLE_IWYU AND iwyu_path)
  set_property(TARGET projecteur PROPERTY CXX_INCLUDE_WHAT_YOU_USE ${iwyu_path})
endif()
