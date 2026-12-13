# SDL locates the app's Contents/Resources with SDL_GetBasePath.
set_target_properties(tilefinch-desktop PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_BUNDLE_NAME "Tilefinch Desktop"
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.tilefinch.desktop.prototype")
target_sources(tilefinch-desktop PRIVATE "${demo}" ${fonts})
set_source_files_properties("${demo}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties(${fonts} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/fonts)
tilefinch_embed_notices(notices)
foreach(path IN LISTS notices)
    tilefinch_notice_directory(dir "${path}")
    target_sources(tilefinch-desktop PRIVATE "${PROJECT_SOURCE_DIR}/${path}")
    set_source_files_properties("${PROJECT_SOURCE_DIR}/${path}" PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources/NOTICES/${dir}")
endforeach()
