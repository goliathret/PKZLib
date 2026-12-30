cmake_minimum_required(VERSION 3.20)
project(PKZLib LANGUAGES C CXX)

option(PKZLIB_BUILD_TOOLS "Build the pkztool command-line utility" ON)
option(PKZLIB_BUILD_TESTS "Build the header compile / round-trip self-test" ON)

if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/contrib/zlib/CMakeLists.txt")
    message(FATAL_ERROR "contrib/zlib is empty: run `git submodule update --init` in PKZLib")
endif()

if(NOT TARGET zlibstatic)
    set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_STATIC ON CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_MINIZIP OFF CACHE BOOL "" FORCE)
    set(ZLIB_INSTALL OFF CACHE BOOL "" FORCE)
    set(ZLIB_PREFIX OFF CACHE BOOL "" FORCE)
    add_subdirectory(contrib/zlib EXCLUDE_FROM_ALL)
endif()

set(PKZLIB_TEXTURES "${CMAKE_CURRENT_SOURCE_DIR}/thirdparty/textures")
if(NOT EXISTS "${PKZLIB_TEXTURES}/rexglue/CMakeLists.txt")
    message(FATAL_ERROR "thirdparty/textures is empty: run `git submodule update --init` in PKZLib")
endif()
if(NOT TARGET rexglue_textures)
    add_subdirectory("${PKZLIB_TEXTURES}/rexglue" EXCLUDE_FROM_ALL)
endif()

set(PKZLIB_SQUISH "${PKZLIB_TEXTURES}/libsquish/lib/src")
add_library(pkzlib_textures STATIC
    Graphics/XenosTexture.cpp
    BaseUtils/BUPng.cpp
    BaseUtils/BUDds.cpp
    BaseUtils/BUImage.cpp
    Resource/RZTexture.cpp
    Resource/Texture/PC.cpp
    Resource/Texture/Xbox360.cpp
    "${PKZLIB_SQUISH}/alpha.cpp"
    "${PKZLIB_SQUISH}/clusterfit.cpp"
    "${PKZLIB_SQUISH}/colourblock.cpp"
    "${PKZLIB_SQUISH}/colourfit.cpp"
    "${PKZLIB_SQUISH}/colourset.cpp"
    "${PKZLIB_SQUISH}/maths.cpp"
    "${PKZLIB_SQUISH}/rangefit.cpp"
    "${PKZLIB_SQUISH}/singlecolourfit.cpp"
    "${PKZLIB_SQUISH}/squish.cpp")
target_include_directories(pkzlib_textures PRIVATE
    "${PKZLIB_TEXTURES}/libsquish/lib/include"
    "${PKZLIB_TEXTURES}/squish_export"
    "${PKZLIB_TEXTURES}/stb")
find_package(Threads REQUIRED)
target_link_libraries(pkzlib_textures PRIVATE rexglue_textures zlibstatic Threads::Threads)

add_library(pkzlib_animation STATIC
    Resource/AnimationTypes.cpp
    Resource/RZHierarchy.cpp
    Resource/RZHAnim.cpp
    Resource/RZAnimEdit.cpp
    Resource/RZModelCopy.cpp
    Resource/RZAnimScene.cpp
    Resource/RZModelFiles.cpp
    Resource/RZModelFit.cpp
    Resource/RZModelScene.cpp
    Resource/detail/GltfFile.cpp
    Resource/detail/GltfSkeleton.cpp
    Resource/detail/ResourcePackage.cpp
    Resource/detail/TriangleStrips.cpp
    Resource/RZCutscene.cpp
    Resource/Fit/FitAtlas.cpp
    Resource/Fit/FitModel.cpp
    Resource/Fit/FitRig.cpp
    Resource/Fit/FitShape.cpp
    Resource/Fit/FitSimplify.cpp
    Resource/Fit/FitSource.cpp
    Resource/RZGeometrySkin.cpp)
target_include_directories(pkzlib_animation PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(pkzlib_animation PUBLIC cxx_std_17)
target_link_libraries(pkzlib_animation PRIVATE zlibstatic)

add_library(pkzlib_resources STATIC
    Resource/Audio/PC.cpp
    Resource/Audio/Streams.cpp
    Resource/Audio/Wwise.cpp
    Resource/Audio/WwiseCodebooks.cpp
    Resource/Audio/WwiseVorbis.cpp
    "${PKZLIB_TEXTURES}/stb/stb_vorbis.c"
    Geo/MaterialInfo.cpp
    Resource/RZEffects.cpp
    Resource/RZEnvironment.cpp
    Resource/RZModelPicture.cpp
    Resource/RZParamGraph.cpp
    Resource/ResourceLookup.cpp
    Resource/TextureUsage.cpp)
target_include_directories(pkzlib_resources PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${PKZLIB_TEXTURES}/stb")
target_compile_features(pkzlib_resources PUBLIC cxx_std_17)
target_link_libraries(pkzlib_resources PRIVATE zlibstatic pkzlib_textures)
target_link_libraries(pkzlib_animation PRIVATE pkzlib_resources)

add_library(pkzlib INTERFACE)
target_include_directories(pkzlib INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/contrib/zlib"
    "${CMAKE_CURRENT_BINARY_DIR}/contrib/zlib")
target_link_libraries(pkzlib INTERFACE zlibstatic pkzlib_textures pkzlib_animation pkzlib_resources)
target_compile_features(pkzlib INTERFACE cxx_std_17)
if(WIN32)
    target_compile_definitions(pkzlib INTERFACE _CRT_SECURE_NO_WARNINGS)
endif()

if(PKZLIB_BUILD_TOOLS)
    add_executable(pkz_author_triggers examples/author_triggers.cpp)
    target_link_libraries(pkz_author_triggers PRIVATE pkzlib)
    add_executable(pkztool tools/pkztool.cpp)
    target_link_libraries(pkztool PRIVATE pkzlib)
    add_executable(pkzanim tools/pkzanim.cpp)
    target_link_libraries(pkzanim PRIVATE pkzlib)
    add_executable(pkzmodel tools/pkzmodel.cpp)
    target_link_libraries(pkzmodel PRIVATE pkzlib)
    add_executable(pkzrip tools/pkzrip.cpp)
    target_link_libraries(pkzrip PRIVATE pkzlib)
    if(MINGW)
        target_link_options(pkzmodel PRIVATE -municode)
        target_link_options(pkzrip PRIVATE -municode)
    endif()
endif()

if(PKZLIB_BUILD_TESTS)
    enable_testing()
    add_executable(pkzlib_arena_runtime_test tests/arena_runtime_test.cpp)
    target_link_libraries(pkzlib_arena_runtime_test PRIVATE pkzlib)
    add_test(NAME pkzlib_arena_runtime COMMAND pkzlib_arena_runtime_test)

    add_executable(pkzlib_enemy_test tests/enemy_test.cpp)
    target_link_libraries(pkzlib_enemy_test PRIVATE pkzlib)
    add_test(NAME pkzlib_enemy COMMAND pkzlib_enemy_test)

    add_executable(pkzlib_encounter_test tests/encounter_test.cpp)
    target_link_libraries(pkzlib_encounter_test PRIVATE pkzlib)
    add_test(NAME pkzlib_encounter COMMAND pkzlib_encounter_test)

    add_executable(pkzlib_insert_test tests/insert_test.cpp)
    target_link_libraries(pkzlib_insert_test PRIVATE pkzlib)
    add_test(NAME pkzlib_insert COMMAND pkzlib_insert_test)

    add_executable(pkzlib_library_test tests/library_test.cpp)
    target_link_libraries(pkzlib_library_test PRIVATE pkzlib)
    add_test(NAME pkzlib_library COMMAND pkzlib_library_test)

    add_executable(pkzlib_selftest tests/selftest.cpp)
    target_link_libraries(pkzlib_selftest PRIVATE pkzlib)
    add_test(NAME pkzlib_selftest COMMAND pkzlib_selftest)

    add_executable(pkzlib_animation_test tests/animation_test.cpp)
    target_link_libraries(pkzlib_animation_test PRIVATE pkzlib)
    add_test(NAME pkzlib_animation COMMAND pkzlib_animation_test)

    add_executable(pkzlib_animation_edit_test tests/animation_edit_test.cpp)
    target_link_libraries(pkzlib_animation_edit_test PRIVATE pkzlib)
    add_test(NAME pkzlib_animation_edit COMMAND pkzlib_animation_edit_test)

    add_executable(pkzlib_animation_scene_test tests/animation_scene_test.cpp)
    target_link_libraries(pkzlib_animation_scene_test PRIVATE pkzlib)
    add_test(NAME pkzlib_animation_scene COMMAND pkzlib_animation_scene_test)

    add_executable(pkzlib_model_files_test tests/model_files_test.cpp)
    target_link_libraries(pkzlib_model_files_test PRIVATE pkzlib)
    add_test(NAME pkzlib_model_files COMMAND pkzlib_model_files_test)

    add_executable(pkzlib_fit_rig_test tests/fit_rig_test.cpp)
    target_link_libraries(pkzlib_fit_rig_test PRIVATE pkzlib)
    add_test(NAME pkzlib_fit_rig COMMAND pkzlib_fit_rig_test)

    add_executable(pkzlib_fit_shape_test tests/fit_shape_test.cpp)
    target_link_libraries(pkzlib_fit_shape_test PRIVATE pkzlib)
    add_test(NAME pkzlib_fit_shape COMMAND pkzlib_fit_shape_test)

    add_executable(pkzlib_fit_simplify_test tests/fit_simplify_test.cpp)
    target_link_libraries(pkzlib_fit_simplify_test PRIVATE pkzlib)
    add_test(NAME pkzlib_fit_simplify COMMAND pkzlib_fit_simplify_test)

    add_executable(pkzlib_fit_atlas_test tests/fit_atlas_test.cpp)
    target_link_libraries(pkzlib_fit_atlas_test PRIVATE pkzlib)
    add_test(NAME pkzlib_fit_atlas COMMAND pkzlib_fit_atlas_test)

    add_executable(pkzlib_model_fit_test tests/model_fit_test.cpp)
    target_link_libraries(pkzlib_model_fit_test PRIVATE pkzlib)
    add_test(NAME pkzlib_model_fit COMMAND pkzlib_model_fit_test)

    add_executable(pkzlib_texture_io_test tests/texture_io_test.cpp)
    target_link_libraries(pkzlib_texture_io_test PRIVATE pkzlib)
    add_test(NAME pkzlib_texture_io COMMAND pkzlib_texture_io_test)

    add_executable(pkzlib_environment_test tests/environment_test.cpp)
    target_link_libraries(pkzlib_environment_test PRIVATE pkzlib)
    add_test(NAME pkzlib_environment COMMAND pkzlib_environment_test)

    add_executable(pkzlib_model_picture_test tests/model_picture_test.cpp)
    target_link_libraries(pkzlib_model_picture_test PRIVATE pkzlib)
    add_test(NAME pkzlib_model_picture COMMAND pkzlib_model_picture_test)

    add_executable(pkzlib_mod_pack_test tests/mod_pack_test.cpp)
    target_link_libraries(pkzlib_mod_pack_test PRIVATE pkzlib)
    add_test(NAME pkzlib_mod_pack COMMAND pkzlib_mod_pack_test)

    add_executable(pkzlib_pc_texture_test tests/pc_texture_test.cpp)
    target_link_libraries(pkzlib_pc_texture_test PRIVATE pkzlib)
    add_test(NAME pkzlib_pc_texture COMMAND pkzlib_pc_texture_test)

    add_executable(pkzlib_pc_model_test tests/pc_model_test.cpp)
    target_link_libraries(pkzlib_pc_model_test PRIVATE pkzlib)
    add_test(NAME pkzlib_pc_model COMMAND pkzlib_pc_model_test)

    add_executable(pkzlib_pc_audio_test tests/pc_audio_test.cpp)
    target_link_libraries(pkzlib_pc_audio_test PRIVATE pkzlib)
    add_test(NAME pkzlib_pc_audio COMMAND pkzlib_pc_audio_test)

    add_executable(pkzlib_pc_wwise_test tests/pc_wwise_test.cpp)
    target_link_libraries(pkzlib_pc_wwise_test PRIVATE pkzlib)
    add_test(NAME pkzlib_pc_wwise COMMAND pkzlib_pc_wwise_test)

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(NAME pkzfields_selftest
                 COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pkzfields.py")
        if(PKZLIB_BUILD_TOOLS)
            add_test(NAME pkz_trigger_authoring
                     COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pkzedit.py"
                             $<TARGET_FILE:pkz_author_triggers> $<TARGET_FILE:pkztool>)
            add_test(NAME pkzlogic_roundtrip
                     COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pkzlogic.py")
            add_test(NAME pkzproject_roundtrip
                     COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pkzproject.py"
                             $<TARGET_FILE:pkztool>)
            add_test(NAME pkztool_authoring
                     COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_pkztool_authoring.py"
                             $<TARGET_FILE:pkztool>)
        endif()
    endif()
endif()
