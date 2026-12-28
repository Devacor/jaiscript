cmake_minimum_required(VERSION 3.20)

# Standalone (configured on its own, as a consumer would): builds JaiScript too. Inside the JaiScript build
# (JAISCRIPT_BUILD_EXAMPLES) it is one more example target over the library already defined there.
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
	project(embed_quickstart LANGUAGES CXX)

	set(CMAKE_CXX_STANDARD 20)
	set(CMAKE_CXX_STANDARD_REQUIRED ON)

	# Default: build JaiScript from source as a subproject. ON: use an installed package
	# (cmake --install from a JaiScript build, then -DCMAKE_PREFIX_PATH=<prefix>).
	option(EMBED_QUICKSTART_FIND_PACKAGE "Use an installed JaiScript through find_package" OFF)

	if(EMBED_QUICKSTART_FIND_PACKAGE)
		find_package(JaiScript 0.8 CONFIG REQUIRED)
	else()
		add_subdirectory(../.. jaiscript)
	endif()
endif()

add_executable(embed_quickstart main.cpp)
target_link_libraries(embed_quickstart PRIVATE JaiScript::jaiscript)

# An installed library carries the MSVC runtime it was built with; a subproject follows ours.
if(EMBED_QUICKSTART_FIND_PACKAGE AND MSVC)
	set_property(TARGET embed_quickstart PROPERTY MSVC_RUNTIME_LIBRARY "${JaiScript_MSVC_RUNTIME_LIBRARY}")
endif()

target_compile_definitions(embed_quickstart PRIVATE
	EMBED_QUICKSTART_SCRIPTS="${CMAKE_CURRENT_SOURCE_DIR}/scripts")

# The same host over source/jaiscript.cpp, the library in one file, as a project without CMake adds it (tools/ci/gates.sh amalgamation).
# One compile of 4 GB and more: no part of the default build, and lightly optimized where the VM's jumps allow it
if(NOT EMBED_QUICKSTART_FIND_PACKAGE)
	add_executable(embed_quickstart_one_file EXCLUDE_FROM_ALL main.cpp ../../source/jaiscript.cpp)
	foreach(usage INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_FEATURES COMPILE_OPTIONS LINK_LIBRARIES)
		set_property(TARGET embed_quickstart_one_file PROPERTY ${usage} $<TARGET_PROPERTY:JaiScript::jaiscript,INTERFACE_${usage}>)
	endforeach()
	target_compile_definitions(embed_quickstart_one_file PRIVATE $<TARGET_PROPERTY:embed_quickstart,COMPILE_DEFINITIONS>)
	if(MSVC)
		target_compile_options(embed_quickstart_one_file PRIVATE /GL- /Zc:inline)
	else()
		target_compile_options(embed_quickstart_one_file PRIVATE $<$<CONFIG:Release>:-O1>)
	endif()
endif()
