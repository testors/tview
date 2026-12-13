# Packaging, included by CMakeLists.txt after the `tview` target exists.
#   macOS:   cmake --install build --prefix dist            a self-contained TView.app, signed ad hoc
#   Windows: cmake --install build --prefix stage           TView.exe with its DLLs, for packaging/windows/tview.iss
#   Linux:   DESTDIR=AppDir cmake --install build           a FHS tree (bin, .desktop, icons, metainfo)
set(TVIEW_PACKAGING_DIR ${CMAKE_CURRENT_LIST_DIR})
set(TVIEW_NOTICES ${CMAKE_CURRENT_SOURCE_DIR}/resources/ThirdPartyNotices.txt)

if(NOT TARGET tview)
    return()
endif()

if(APPLE)
    set(TVIEW_ICNS ${TVIEW_PACKAGING_DIR}/macos/TView.icns)
    target_sources(tview PRIVATE ${TVIEW_ICNS} ${TVIEW_NOTICES})
    set_source_files_properties(${TVIEW_ICNS} ${TVIEW_NOTICES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(tview PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST ${TVIEW_PACKAGING_DIR}/macos/Info.plist.in
        MACOSX_BUNDLE_GUI_IDENTIFIER local.tview.viewer
        MACOSX_BUNDLE_BUNDLE_NAME TView
        MACOSX_BUNDLE_ICON_FILE TView.icns
        MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
        MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
        MACOSX_BUNDLE_COPYRIGHT "TView")
    # Room for install_name_tool to rewrite library paths when bundling.
    target_link_options(tview PRIVATE -Wl,-headerpad_max_install_names)
    install(TARGETS tview BUNDLE DESTINATION .)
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
    install(FILES ${TVIEW_NOTICES} DESTINATION .)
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
    install(FILES ${TVIEW_NOTICES} DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/tview)
endif()
