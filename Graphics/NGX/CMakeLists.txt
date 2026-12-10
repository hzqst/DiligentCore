cmake_minimum_required(VERSION 3.11)

# A single NGX loader/state owner even when SR and RR are loaded as separate DLLs.
FetchContent_Declare(DLSS-Headers
    GIT_REPOSITORY https://github.com/hzqst/DLSS-Headers.git
    GIT_TAG 1a085c2116d9b4e04b864c7bffa56775eee51c1b
)
FetchContent_MakeAvailable(DLSS-Headers)

add_library(Diligent-NGX-shared SHARED src/NGXRuntime.cpp)
target_include_directories(Diligent-NGX-shared PUBLIC include PRIVATE ../../ThirdParty/Vulkan-Headers/include)
target_compile_definitions(Diligent-NGX-shared PRIVATE DILIGENT_NGX_EXPORTS)
target_link_libraries(Diligent-NGX-shared PUBLIC DLSS-Headers PRIVATE Diligent-BuildSettings Diligent-Common)
if(PLATFORM_WIN32)
    # NGX.def re-exports the NGX entry points that the SR and RR providers call through this module.
    target_sources(Diligent-NGX-shared PRIVATE src/NGX.def)
    target_link_libraries(Diligent-NGX-shared PRIVATE DLSS-NGX)
    set_dll_output_name(Diligent-NGX-shared DiligentNGX)
else()
    # The whole loader goes into the module, so that the providers' NGX entry points resolve to this one copy and its
    # state; NGX.map exports them with the Diligent API.
    target_link_whole_archive(Diligent-NGX-shared DLSS-NGX)
    target_link_options(Diligent-NGX-shared PRIVATE "LINKER:--version-script=${CMAKE_CURRENT_SOURCE_DIR}/src/NGX.map")
    set_target_properties(Diligent-NGX-shared PROPERTIES
        OUTPUT_NAME DiligentNGX
        LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/NGX.map"
    )
endif()
set_common_target_properties(Diligent-NGX-shared)
set_target_properties(Diligent-NGX-shared PROPERTIES FOLDER DiligentCore/Graphics)

function(copy_diligent_ngx_runtime TARGET_NAME)
    add_custom_command(TARGET ${TARGET_NAME} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:Diligent-NGX-shared>" "$<TARGET_FILE_DIR:${TARGET_NAME}>"
        VERBATIM)
endfunction()

if(DILIGENT_INSTALL_CORE)
    install_core_lib(Diligent-NGX-shared)
    # The DLSS runtimes go where install_core_lib puts the NGX module, which NGX searches for them.
    if(PLATFORM_WIN32)
        set(DLSS_RUNTIME_INSTALL_DIR "${CMAKE_INSTALL_BINDIR}/${DILIGENT_CORE_DIR}/$<CONFIG>")
    else()
        set(DLSS_RUNTIME_INSTALL_DIR "${CMAKE_INSTALL_LIBDIR}/${DILIGENT_CORE_DIR}/$<CONFIG>")
    endif()
    if(SUPER_RESOLUTION_SUPPORTED)
        install(FILES "${DLSS_BIN_DIR}/${_DLSS_SR_RUNTIME_NAME}" DESTINATION "${DLSS_RUNTIME_INSTALL_DIR}")
    endif()
    if(RAY_RECONSTRUCTION_SUPPORTED)
        install(FILES "${DLSS_BIN_DIR}/${_DLSS_RR_RUNTIME_NAME}" DESTINATION "${DLSS_RUNTIME_INSTALL_DIR}")
    endif()
endif()
