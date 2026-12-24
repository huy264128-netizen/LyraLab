add_executable(ExtensionHost)
lyralab_add_sources(ExtensionHost)
target_link_libraries(ExtensionHost PRIVATE Qt6::Core LyraLab::CABI)
set_target_properties(ExtensionHost PROPERTIES OUTPUT_NAME LyraLabExtensionHost)
