# SDL locates the app's Contents/Resources with SDL_GetBasePath.
set_target_properties(tilefinch-desktop PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME "Tilefinch Desktop"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.tilefinch.desktop.prototype")
target_sources(tilefinch-desktop PRIVATE "${demo}" ${fonts})
set_source_files_properties("${demo}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties(${fonts} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/fonts)
