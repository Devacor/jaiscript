# jai_old_reel - demoscene tech reel: every effect is script, C++ is a thin console host.
# The host is a shared, script-runtime-agnostic core (old_reel_host) driven through a
# small adapter interface (old_reel_host.hpp).

function(old_reel_msvc_settings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W3 /EHsc /permissive- /bigobj)
    endif()
endfunction()

# --- shared host core: console/VT filter, keys, timing, rng, flags, harnesses ---
add_library(old_reel_host STATIC old_reel_host.cpp)
target_include_directories(old_reel_host PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
old_reel_msvc_settings(old_reel_host)
if(WIN32)
    target_link_libraries(old_reel_host PUBLIC winmm)
endif()

# --- jai_old_reel: the JaiScript original (always built) ---
add_executable(jai_old_reel old_reel_adapter_jai.cpp)
target_link_libraries(jai_old_reel PRIVATE old_reel_host jaiscript)
old_reel_msvc_settings(jai_old_reel)

# The exe prefers the source scenes dir (live-editable for the 'r' hot reload),
# falling back to old_reel_scenes/ next to the binary.
target_compile_definitions(jai_old_reel PRIVATE
    JAI_OLD_REEL_SOURCE_SCENES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/scenes"
)

add_custom_command(TARGET jai_old_reel POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/scenes
        $<TARGET_FILE_DIR:jai_old_reel>/old_reel_scenes
)
