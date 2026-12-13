# Packaging, included by CMakeLists.txt after the `tview` target exists.
#   macOS:   cmake --install build --prefix dist            a self-contained TView.app, signed ad hoc
#   Windows: cmake --install build --prefix stage           TView.exe with its DLLs, for packaging/windows/tview.iss
#   Linux:   DESTDIR=AppDir cmake --install build           a FHS tree (bin, .desktop, icons, metainfo)
set(TVIEW_PACKAGING_DIR ${CMAKE_CURRENT_LIST_DIR})
set(TVIEW_LICENSE ${CMAKE_CURRENT_SOURCE_DIR}/LICENSE)
set(TVIEW_NOTICES ${CMAKE_CURRENT_SOURCE_DIR}/resources/ThirdPartyNotices.txt)

if(NOT TARGET tview)
    return()
endif()

# Libraries from vcpkg ship with the app (Windows and macOS), and so do their licenses: one file per port.
set(TVIEW_VCPKG_LIBRARIES "")
set(TVIEW_VCPKG_LICENSES "")
if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
    set(TVIEW_VCPKG_LIBRARIES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/lib")
    file(GLOB TVIEW_VCPKG_LICENSES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/*/copyright")
endif()
function(tview_install_licenses destination)
    foreach(license IN LISTS TVIEW_VCPKG_LICENSES)
        get_filename_component(port "${license}" DIRECTORY)
        get_filename_component(port "${port}" NAME)
        install(FILES "${license}" DESTINATION "${destination}" RENAME "${port}.txt")
    endforeach()
endfunction()

if(APPLE)
    set(TVIEW_ICNS ${TVIEW_PACKAGING_DIR}/macos/TView.icns)
    target_sources(tview PRIVATE ${TVIEW_ICNS} ${TVIEW_LICENSE} ${TVIEW_NOTICES})
    set_source_files_properties(${TVIEW_ICNS} ${TVIEW_LICENSE} ${TVIEW_NOTICES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(tview PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST ${TVIEW_PACKAGING_DIR}/macos/Info.plist.in
        MACOSX_BUNDLE_GUI_IDENTIFIER local.tview.viewer
        MACOSX_BUNDLE_BUNDLE_NAME TView
        MACOSX_BUNDLE_ICON_FILE TView.icns
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
        MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
        MACOSX_BUNDLE_COPYRIGHT "TView")
    # Room for install_name_tool to rewrite library paths when bundling. Libraries named @rpath/…
    # (vcpkg's) keep their names and are found in the bundle's Frameworks folder.
    target_link_options(tview PRIVATE -Wl,-headerpad_max_install_names)
    set_target_properties(tview PROPERTIES INSTALL_RPATH "@executable_path/../Frameworks")
    install(TARGETS tview BUNDLE DESTINATION .)
    # Before bundle.cmake, which signs the finished bundle.
    tview_install_licenses(TView.app/Contents/Resources/licenses)
    install(CODE "set(TVIEW_LIBRARY_DIRS \"${TVIEW_VCPKG_LIBRARIES}\")")
    install(SCRIPT ${TVIEW_PACKAGING_DIR}/macos/bundle.cmake)

elseif(WIN32)
    if(MSVC)
        # Common controls 6, per-monitor DPI and long paths. MinGW embeds it through tview.rc instead.
        target_sources(tview PRIVATE ${TVIEW_PACKAGING_DIR}/windows/tview.manifest)
    endif()
    # DLLs of wxWidgets, libarchive, libheif and the rest: vcpkg's bin folder, or next to the build.
    set(TVIEW_DLL_DIRS "${CMAKE_BINARY_DIR}")
    if(VCPKG_INSTALLED_DIR AND VCPKG_TARGET_TRIPLET)
        list(APPEND TVIEW_DLL_DIRS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/bin")
    endif()
    if(CMAKE_CROSSCOMPILING)
        # A cross build (MinGW on Linux) only checks that the Windows code compiles; no deployable folder.
        install(TARGETS tview RUNTIME DESTINATION .)
    else()
        install(TARGETS tview
            RUNTIME_DEPENDENCIES
                PRE_EXCLUDE_REGEXES "^[Aa][Pp][Ii]-[Mm][Ss]-" "^[Ee][Xx][Tt]-[Mm][Ss]-"
                POST_EXCLUDE_REGEXES "[/\\\\][Ww][Ii][Nn][Dd][Oo][Ww][Ss][/\\\\]"
                DIRECTORIES ${TVIEW_DLL_DIRS}
            RUNTIME DESTINATION .)
    endif()
    install(FILES ${TVIEW_LICENSE} DESTINATION . RENAME LICENSE.txt)
    install(FILES ${TVIEW_NOTICES} DESTINATION .)
    tview_install_licenses(licenses)
    # The Visual C++ runtime next to the app, so that a per-user install needs no administrator.
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION .)
    set(CMAKE_INSTALL_UCRT_LIBRARIES OFF)
    include(InstallRequiredSystemLibraries)

elseif(UNIX)
    include(GNUInstallDirs)
    install(TARGETS tview RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES ${TVIEW_PACKAGING_DIR}/linux/tview.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES ${TVIEW_PACKAGING_DIR}/linux/tview.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
    foreach(size 16 32 48 64 128 256 512)
        install(FILES ${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/tview-${size}.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps RENAME tview.png)
    endforeach()
    install(FILES ${TVIEW_LICENSE} ${TVIEW_NOTICES} DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/tview)
endif()
