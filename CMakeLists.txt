cmake_minimum_required(VERSION 3.13)
project(MarbleMarcher VERSION "1.4.6")
set(CMAKE_CXX_STANDARD 17)

configure_file(src/config.h.in config.h)

# A prefix with the libraries the system doesn't give (tools/deps.sh linux|win64|mac).
set(MM_DEPS "" CACHE PATH "Prefix of the game's dependencies built by tools/deps.sh")
if(MM_DEPS AND NOT IS_ABSOLUTE "${MM_DEPS}")
	get_filename_component(MM_DEPS "${MM_DEPS}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
endif()

# The FPV drone (FPV_DRONE.md): libfpv, from a libfpv checkout and its build folder.
option(FPV_DRONE "Fly a Betaflight-flown FPV drone through the fractals (libfpv)" OFF)

if (WIN32 AND MINGW)
	# MinGW-w64 (cross-compiled from Linux, cmake/mingw-w64-x86_64.cmake): everything from MM_DEPS
	if(NOT MM_DEPS)
		message(FATAL_ERROR "MinGW builds take their libraries from tools/deps.sh win64: pass -DMM_DEPS=deps/win64")
	endif()
	set(BIT 64)
	set(SFML_STATIC_LIBRARIES TRUE)
	set(SFML_DIR ${MM_DEPS}/lib/cmake/SFML)
	find_package(SFML 2.5 COMPONENTS system window graphics audio main REQUIRED)
	set(EIGEN3_INCLUDE_DIR ${MM_DEPS}/include/eigen3)
	set(GLM_INCLUDE_DIR ${MM_DEPS}/include)
	set(GLEW_INCLUDE_DIRS ${MM_DEPS}/include)
	set(GLEW_LIBRARIES ${MM_DEPS}/lib/libglew32s.a opengl32)
	set(ATB_LIB ${MM_DEPS}/lib/AntTweakBar64.lib)
	set(ATB_INCLUDE_DIR ${MM_DEPS}/include)
	# SFML's package names some system libraries in another case (OpenGL32): tools/deps.sh puts
	# copies under those names here
	link_directories(${MM_DEPS}/lib)
elseif (WIN32)
	#CHECK THE BITNESS
	if(CMAKE_SIZEOF_VOID_P EQUAL 8)
	    set(BIT 64)
	elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
	    set(BIT 32)
	endif()

	## DEPENDENCIES
	set(GLEW_DIR C:/Libraries/GLEW/)
	set(GLEW_INCLUDE_DIRS ${GLEW_DIR}/include)
	set(SDK_DIRECTORY "C:/Program Files (x86)/Microsoft SDKs")
	set(EIGEN3_INCLUDE_DIR C:/Libraries/eigen3/)
	set(GLM_INCLUDE_DIR C:/Libraries/glm)
	set(SFML_STATIC_LIBRARIES TRUE)
	set(ANTTWEAKBAR_DIR C:/Libraries/AntTweakBar)
	set(ATB_INCLUDE_DIR ${ANTTWEAKBAR_DIR}/include)

	if(BIT EQUAL 32)
	#32 bit compilation
		set(SFML_DIR C:/Libraries/SFML-2.5.1/lib/cmake/SFML)
		set(SFML_INCLUDE_DIR C:/Libraries/SFML-2.5.1/include)
		set(ATB_LIB ${ANTTWEAKBAR_DIR}/lib/AntTweakBar.lib)
		set(GLEW_LIBRARIES ${GLEW_DIR}/lib/Release/Win32/glew32.lib)
	else()
	#64 bit compilation
		set(SFML_DIR C:/Libraries/SFML-2.5.1_64/lib/cmake/SFML)
		set(SFML_INCLUDE_DIR C:/Libraries/SFML-2.5.1_64/include)
		set(ATB_LIB ${ANTTWEAKBAR_DIR}/lib/AntTweakBar64.lib)
		set(GLEW_LIBRARIES ${GLEW_DIR}/lib/Release/x64/glew32.lib)
	endif()

	find_package(SFML 2.5 COMPONENTS system window graphics audio REQUIRED)

elseif(UNIX)
	set(SFML_STATIC_LIBRARIES FALSE)
	if(MM_DEPS)
		list(PREPEND CMAKE_PREFIX_PATH ${MM_DEPS})
	endif()
	find_package(SFML 2.5 COMPONENTS system window graphics audio REQUIRED)
	find_package(GLEW REQUIRED)
	find_package(OpenGL REQUIRED)
	find_package(Eigen3 REQUIRED)
	find_package(glm REQUIRED)
	# AntTweakBar: the static one of tools/deps.sh, or a system one
	find_path(ATB_INCLUDE_DIR AntTweakBar.h HINTS ${MM_DEPS}/include)
	find_library(ATB_LIB NAMES libAntTweakBar.a AntTweakBar HINTS ${MM_DEPS}/lib)
	if(NOT ATB_LIB)
		message(FATAL_ERROR "AntTweakBar not found: run tools/deps.sh linux (or mac) and pass -DMM_DEPS=deps/<target>")
	endif()
endif()


## TARGETS
add_subdirectory(src)
target_include_directories(MarbleMarcherSources PUBLIC
  src
  ${EIGEN3_INCLUDE_DIR}
  ${GLEW_INCLUDE_DIRS}
  ${OpenGL_INCLUDE_DIRS}
  ${GLM_INCLUDE_DIR}
  ${ATB_INCLUDE_DIR}
  ${PROJECT_BINARY_DIR}
)

include_directories(${PROJECT_BINARY_DIR})
include_directories(${GLM_INCLUDE_DIR})
include_directories(${ATB_INCLUDE_DIR})

if(WIN32 AND NOT MINGW)
	target_include_directories(MarbleMarcherSources PUBLIC
	  ${SFML_INCLUDE_DIR}
	  ${ANTTWEAKBAR_DIR}/include
	)
	include_directories(${ANTTWEAKBAR_DIR}/include)
	include_directories(${SDK_DIRECTORY}/Windows/v7.1/Include)
elseif(UNIX)
	target_link_libraries(MarbleMarcherSources PUBLIC sfml-graphics sfml-audio)
	target_include_directories(MarbleMarcherSources PUBLIC
	  src
	  ${EIGEN3_INCLUDE_DIR}
	)
endif()

target_compile_definitions(MarbleMarcherSources PRIVATE SFML_STATIC)
if(MINGW)
	target_compile_definitions(MarbleMarcherSources PUBLIC GLEW_STATIC)
	target_link_libraries(MarbleMarcherSources PUBLIC sfml-graphics sfml-audio)
endif()

if(WIN32)
  set(MM_WIN32_SOURCES src/Main.cpp)
  if(MINGW)
    # Resource.rc is UTF-16, which windres can't read: the icon and the version info from here
    enable_language(RC)
    list(APPEND MM_WIN32_SOURCES src/fpv/game.rc)
  else()
    list(APPEND MM_WIN32_SOURCES src/Resource.rc assets/icon.ico)
  endif()
  add_executable(MarbleMarcher WIN32 ${MM_WIN32_SOURCES})
  set_source_files_properties(icon.ico Resource.rc PROPERTIES LANGUAGE RC)
else()
  add_executable(MarbleMarcher src/Main.cpp)
endif()

#ADD A COMMAND TO COPY THE FILES FROM GAME_FOLDER TO COMPILATION FOLDER
add_custom_command(TARGET MarbleMarcher PRE_BUILD
                   COMMAND ${CMAKE_COMMAND} -E copy_directory
                       ${CMAKE_SOURCE_DIR}/game_folder $<TARGET_FILE_DIR:MarbleMarcher>)

if(MINGW)
	# the DLLs a MinGW build runs with: AntTweakBar's own and OpenAL's
	add_custom_command(TARGET MarbleMarcher PRE_BUILD
	           COMMAND ${CMAKE_COMMAND} -E copy_directory
	               ${MM_DEPS}/bin $<TARGET_FILE_DIR:MarbleMarcher>)
elseif(WIN32)
	if(BIT EQUAL 32)
		add_custom_command(TARGET MarbleMarcher PRE_BUILD
		           COMMAND ${CMAKE_COMMAND} -E copy_directory
		               ${CMAKE_SOURCE_DIR}/bin32 $<TARGET_FILE_DIR:MarbleMarcher>)
	else()
		add_custom_command(TARGET MarbleMarcher PRE_BUILD
		           COMMAND ${CMAKE_COMMAND} -E copy_directory
		               ${CMAKE_SOURCE_DIR}/bin64 $<TARGET_FILE_DIR:MarbleMarcher>)
	endif()
endif()

if(CMAKE_COMPILER_IS_GNUCC)
  # needed for gcc 4.6+
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fpermissive")
endif()

target_compile_definitions(MarbleMarcher PRIVATE SFML_STATIC)
if(MINGW)
	target_link_libraries(MarbleMarcher
	  MarbleMarcherSources
	  ${ATB_LIB}
	  ${GLEW_LIBRARIES}
	  sfml-graphics
	  sfml-window
	  sfml-audio
	  sfml-system
	  sfml-main
	)
	# one executable without MinGW's runtime DLLs
	target_link_options(MarbleMarcher PRIVATE -static -static-libgcc -static-libstdc++)
elseif(WIN32)
	target_link_libraries(MarbleMarcher
	  MarbleMarcherSources
	  ${ATB_LIB}
	  ${GLEW_LIBRARIES}
	  sfml-system
	  sfml-window
	  sfml-graphics
	  sfml-audio
	)
elseif(UNIX)
	if(ATB_LIB MATCHES "\\.a$")
		# the static AntTweakBar of tools/deps.sh draws with OpenGL and uses X11 (Cocoa on macOS)
		if(APPLE)
			set(ATB_DEPS "-framework AppKit")
		else()
			find_package(X11 REQUIRED)
			set(ATB_DEPS ${X11_LIBRARIES} ${CMAKE_DL_LIBS})
		endif()
	endif()
	target_link_libraries(MarbleMarcher
		MarbleMarcherSources
		${ATB_LIB}
		${ATB_DEPS}
		GLEW::GLEW
		OpenGL::GL
		$<$<AND:$<CXX_COMPILER_ID:GNU>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,9.1>>:stdc++fs>
		sfml-system
		sfml-window
		sfml-graphics
		sfml-audio
	)
	install(TARGETS MarbleMarcher
	    COMPONENT linapp
	    RUNTIME DESTINATION "/home/MMCE"
	    LIBRARY DESTINATION "/home/MMCE"
	    DESTINATION "/home/MMCE"
	)

	install(DIRECTORY "${PROJECT_SOURCE_DIR}/game_folder/" DESTINATION "/home/MMCE")

	set(CPACK_PACKAGE_NAME "MarbleMarcher")
	set(CPACK_PACKAGE_VENDOR "MarbleMarcher")
	set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "A ray marched marble game")
	set(CPACK_PACKAGE_VERSION "${MM_VERSION}")
	set(CPACK_PACKAGE_VERSION_MAJOR "1")
	set(CPACK_PACKAGE_VERSION_MINOR "4")
	set(CPACK_PACKAGE_VERSION_PATCH "6")

	SET(CPACK_GENERATOR "DEB")
	SET(CPACK_DEBIAN_PACKAGE_MAINTAINER "KK") #required
	INCLUDE(CPack)
endif()

## THE FPV DRONE
# The build info (libfpv's F8 > About, the executable's version info), written at build time
add_custom_target(fpv_build_info
	COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_SOURCE_DIR} -DOUT=${PROJECT_BINARY_DIR}/fpv_build_info.h
	        -DVERSION=${PROJECT_VERSION}-fpv -P ${CMAKE_SOURCE_DIR}/cmake/build_info.cmake
	BYPRODUCTS ${PROJECT_BINARY_DIR}/fpv_build_info.h
	COMMENT "Build info")
add_dependencies(MarbleMarcher fpv_build_info)

if(FPV_DRONE)
	set(LIBFPV_DIR "${CMAKE_SOURCE_DIR}/../libfpv" CACHE PATH "libfpv checkout")
	get_filename_component(LIBFPV_DIR "${LIBFPV_DIR}" ABSOLUTE)
	# Kamikaze builds need a libfpv built with -DLIBFPV_KAMIKAZE=ON (its build folders get a
	# -kamikaze suffix): the game and libfpv must be of one kind, as fpv_frame's layout differs
	# (libfpv docs/INTEGRATION.md "Build the game for the same kind of libfpv"). On by default on a
	# kamikaze dev machine (LIBFPV_KAMIKAZE_DEV=1 or true, libfpv CLAUDE.md); CI never sets it.
	set(_kamikaze_default OFF)
	if("$ENV{LIBFPV_KAMIKAZE_DEV}" STREQUAL "1" OR "$ENV{LIBFPV_KAMIKAZE_DEV}" STREQUAL "true")
		set(_kamikaze_default ON)
	endif()
	option(FPV_KAMIKAZE "Build for a kamikaze libfpv (-DLIBFPV_KAMIKAZE=ON)" ${_kamikaze_default})
	if(FPV_KAMIKAZE)
		set(_suffix "-kamikaze")
	endif()
	if(WIN32)
		set(_platform win)
		set(LIBFPV_RUNTIME libfpv.dll)
	elseif(APPLE)
		set(_platform mac)
		set(LIBFPV_RUNTIME libfpv.0.dylib)
	else()
		set(_platform linux)
		set(LIBFPV_RUNTIME libfpv.so.0)
	endif()
	set(LIBFPV_BUILD "${LIBFPV_DIR}/build/${_platform}${_suffix}" CACHE PATH "libfpv build folder")
	get_filename_component(LIBFPV_BUILD "${LIBFPV_BUILD}" ABSOLUTE)
	if(NOT EXISTS "${LIBFPV_BUILD}/${LIBFPV_RUNTIME}")
		message(FATAL_ERROR "${LIBFPV_BUILD}/${LIBFPV_RUNTIME} not found: build libfpv first (its README), or set LIBFPV_BUILD")
	endif()
	# a libfpv of the other kind would fill every frame shifted: stop here instead
	if(EXISTS "${LIBFPV_BUILD}/CMakeCache.txt")
		file(STRINGS "${LIBFPV_BUILD}/CMakeCache.txt" _k REGEX "^LIBFPV_KAMIKAZE:BOOL=")
		string(REGEX REPLACE "^LIBFPV_KAMIKAZE:BOOL=" "" _k "${_k}")
		if(NOT _k STREQUAL "")
			if(_k)
				set(_lib_kamikaze ON)
			else()
				set(_lib_kamikaze OFF)
			endif()
			if(FPV_KAMIKAZE)
				set(_game_kamikaze ON)
			else()
				set(_game_kamikaze OFF)
			endif()
			if(NOT _lib_kamikaze STREQUAL _game_kamikaze)
				message(FATAL_ERROR "${LIBFPV_BUILD} is a libfpv with LIBFPV_KAMIKAZE=${_lib_kamikaze} but FPV_KAMIKAZE=${_game_kamikaze}: "
				        "configure with -DFPV_KAMIKAZE=${_lib_kamikaze} or pick another LIBFPV_BUILD")
			endif()
		endif()
	endif()
	message(STATUS "FPV drone: libfpv from ${LIBFPV_BUILD} (kamikaze ${FPV_KAMIKAZE})")

	target_sources(MarbleMarcher PRIVATE src/fpv/fpv_mm.cpp src/fpv/fpv_mm_gl.cpp)
	target_compile_definitions(MarbleMarcher PRIVATE FPV_DRONE)
	target_compile_definitions(MarbleMarcherSources PUBLIC FPV_DRONE)
	target_include_directories(MarbleMarcher PRIVATE ${LIBFPV_DIR}/include ${LIBFPV_DIR}/docs/renderers)
	target_include_directories(MarbleMarcherSources PUBLIC ${LIBFPV_DIR}/include)
	if(FPV_KAMIKAZE)
		target_compile_definitions(MarbleMarcher PRIVATE LIBFPV_KAMIKAZE=1)
		target_compile_definitions(MarbleMarcherSources PUBLIC LIBFPV_KAMIKAZE=1)
	endif()
	if(WIN32)
		target_link_libraries(MarbleMarcher ${LIBFPV_BUILD}/libfpv.dll.a)
	elseif(APPLE)
		target_link_libraries(MarbleMarcher ${LIBFPV_BUILD}/${LIBFPV_RUNTIME})
		set_target_properties(MarbleMarcher PROPERTIES BUILD_RPATH "@executable_path" INSTALL_RPATH "@executable_path")
	else()
		target_link_libraries(MarbleMarcher ${LIBFPV_BUILD}/${LIBFPV_RUNTIME})
		set_target_properties(MarbleMarcher PROPERTIES BUILD_RPATH "\$ORIGIN" INSTALL_RPATH "\$ORIGIN")
	endif()
	# the game needs libfpv next to it at run time
	add_custom_command(TARGET MarbleMarcher POST_BUILD
		COMMAND ${CMAKE_COMMAND} -E copy_if_different ${LIBFPV_BUILD}/${LIBFPV_RUNTIME} $<TARGET_FILE_DIR:MarbleMarcher>/${LIBFPV_RUNTIME})

	# A Betaflight `diff all` every new pilot starts from (imported on the first run)
	set(FPV_BF_CONFIG "" CACHE FILEPATH "Betaflight diff all imported on the first run")
	if(FPV_BF_CONFIG)
		get_filename_component(FPV_BF_CONFIG "${FPV_BF_CONFIG}" ABSOLUTE)
		target_compile_definitions(MarbleMarcher PRIVATE FPV_BF_CONFIG="libfpv_bf_config.txt")
		add_custom_command(TARGET MarbleMarcher POST_BUILD
			COMMAND ${CMAKE_COMMAND} -E copy_if_different ${FPV_BF_CONFIG} $<TARGET_FILE_DIR:MarbleMarcher>/libfpv_bf_config.txt)
	endif()
endif()
