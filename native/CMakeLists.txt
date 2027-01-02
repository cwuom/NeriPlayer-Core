cmake_minimum_required(VERSION 3.22.1)

project(neriplayer_core LANGUAGES CXX)

option(NERI_CORE_TESTS "Build the native tests" ${PROJECT_IS_TOP_LEVEL})
option(NERI_CORE_WERROR "Treat warnings as errors" ${PROJECT_IS_TOP_LEVEL})

include(cmake/NeriCoreTarget.cmake)

# 每个目录里只放平台无关的源码，新增文件会被三端的构建自动收进去
neri_core_library(neri_dsp_core dsp OPTIMIZE RELEASE)
neri_core_library(neri_vocalsep_core vocalsep OPTIMIZE ALWAYS)
neri_core_library(neri_lyricalign_core lyricalign OPTIMIZE ALWAYS)
target_link_libraries(neri_lyricalign_core PRIVATE neri_vocalsep_core)
neri_core_library(neri_spatial_core spatial OPTIMIZE ALWAYS)
target_link_libraries(neri_spatial_core PUBLIC neri_vocalsep_core PRIVATE neri_lyricalign_core)

if(NERI_CORE_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
