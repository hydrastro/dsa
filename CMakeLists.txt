cmake_minimum_required(VERSION 3.16)
project(dsa LANGUAGES C)
include(GNUInstallDirs)

set(DSA_MODULES "" CACHE STRING "Modules for a static subset, separated by semicolons")
set(DSA_HOST_GEN_UCD "" CACHE FILEPATH "Host Unicode generator for cross builds")
option(DSA_NO_STDBOOL "Represent booleans with unsigned char throughout the C build" OFF)
option(DSA_NO_DEFAULT_HEAP "Start contexts without a default allocator" OFF)

set(version_header "${CMAKE_CURRENT_SOURCE_DIR}/include/dsa/core/version.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${version_header}")
file(STRINGS "${version_header}" abi_line REGEX "^#define DSA_ABI_VERSION ")
string(REGEX MATCH "[0-9]+" dsa_abi "${abi_line}")
file(STRINGS "${version_header}" version_line REGEX "^#define DSA_VERSION_STRING ")
string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" dsa_version "${version_line}")

if(NOT "${DSA_MODULES}" STREQUAL "")
  find_package(Python3 3.7 REQUIRED COMPONENTS Interpreter)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
               tools/modules.py tools/modules.txt)
  execute_process(COMMAND "${Python3_EXECUTABLE}" tools/modules.py select ${DSA_MODULES}
                  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                  RESULT_VARIABLE result OUTPUT_VARIABLE chosen
                  OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT result EQUAL 0 OR NOT chosen)
    message(FATAL_ERROR "Could not select DSA modules")
  endif()
  string(REPLACE " " ";" sources "${chosen}")
  list(TRANSFORM sources PREPEND "src/")
  list(TRANSFORM sources APPEND ".c")
  add_library(dsa STATIC ${sources})
else()
  file(GLOB sources CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
       src/core/*.c src/structures/*.c src/algorithms/*.c)
  add_library(dsa ${sources})
endif()

# Restrict the full shared library to declarations from the installed API.
if(BUILD_SHARED_LIBS AND "${DSA_MODULES}" STREQUAL "")
  set(api "${CMAKE_CURRENT_SOURCE_DIR}/tools/exports.txt")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${api}")
  file(STRINGS "${api}" symbols)
  set(exports "${CMAKE_CURRENT_BINARY_DIR}/dsa.exports")
  if(WIN32)
    string(JOIN "\n" names ${symbols})
    file(WRITE "${exports}.def" "EXPORTS\n${names}\n")
    target_sources(dsa PRIVATE "${exports}.def")
  elseif(APPLE)
    string(JOIN "\n_" names ${symbols})
    file(WRITE "${exports}" "_${names}\n")
    target_link_options(dsa PRIVATE "LINKER:-exported_symbols_list,${exports}")
    set_property(TARGET dsa APPEND PROPERTY LINK_DEPENDS "${exports}")
  elseif(CMAKE_EXECUTABLE_FORMAT STREQUAL "ELF")
    string(JOIN ";\n" names ${symbols})
    file(WRITE "${exports}" "{ global:\n${names};\nlocal: *; };\n")
    target_link_options(dsa PRIVATE "LINKER:--version-script,${exports}")
    set_property(TARGET dsa APPEND PROPERTY LINK_DEPENDS "${exports}")
  endif()
endif()

add_library(dsa::dsa ALIAS dsa)
set_target_properties(dsa PROPERTIES C_STANDARD 90 C_STANDARD_REQUIRED YES
                      C_EXTENSIONS OFF SOVERSION "${dsa_abi}")
target_include_directories(dsa PUBLIC
    "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
    "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>"
    PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
if(DSA_NO_STDBOOL)
  target_compile_definitions(dsa PUBLIC DS_NO_STDBOOL)
endif()
if(DSA_NO_DEFAULT_HEAP)
  target_compile_definitions(dsa PRIVATE DS_NO_DEFAULT_HEAP)
endif()
if(UNIX)
  target_link_libraries(dsa PUBLIC m)
endif()
if("src/algorithms/robust_predicates.c" IN_LIST sources)
  if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    set_source_files_properties(src/algorithms/robust_predicates.c
                                PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
  elseif(MSVC)
    set_source_files_properties(src/algorithms/robust_predicates.c
                                PROPERTIES COMPILE_OPTIONS "/fp:strict")
  endif()
endif()

if("src/structures/unicode_runtime.c" IN_LIST sources)
  if(DSA_HOST_GEN_UCD)
    set(generator "${DSA_HOST_GEN_UCD}")
  elseif(CMAKE_CROSSCOMPILING)
    message(FATAL_ERROR "Set DSA_HOST_GEN_UCD to a host build of tools/gen_ucd.c")
  else()
    add_executable(dsa_gen_ucd tools/gen_ucd.c)
    set_target_properties(dsa_gen_ucd PROPERTIES C_STANDARD 90 C_EXTENSIONS OFF)
    set(generator dsa_gen_ucd)
  endif()
  set(gen "${CMAKE_CURRENT_BINARY_DIR}/generated")
  set(data "${CMAKE_CURRENT_SOURCE_DIR}/data")
  add_custom_command(
    OUTPUT "${gen}/unicode_tables.c" "${gen}/unicode_tables.h"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${gen}"
    COMMAND ${generator}
            --unicode-data "${data}/UnicodeData.txt"
            --case-folding "${data}/CaseFolding.txt"
            --comp-excl "${data}/CompositionExclusions.txt"
            --gb-prop "${data}/GraphemeBreakProperty.txt"
            --emoji-data "${data}/emoji-data.txt"
            --derived-core "${data}/DerivedCoreProperties.txt"
            --out-c "${gen}/unicode_tables.c" --out-h "${gen}/unicode_tables.h"
    DEPENDS ${generator} data/UnicodeData.txt data/CaseFolding.txt
            data/CompositionExclusions.txt data/GraphemeBreakProperty.txt
            data/emoji-data.txt data/DerivedCoreProperties.txt
    VERBATIM)
  target_sources(dsa PRIVATE "${gen}/unicode_tables.c" "${gen}/unicode_tables.h")
endif()

if("${DSA_MODULES}" STREQUAL "" AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  install(TARGETS dsa EXPORT dsaTargets
          ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
          LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
          RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
  install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
  install(EXPORT dsaTargets NAMESPACE dsa:: FILE dsaConfig.cmake
          DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/dsa")
  include(CMakePackageConfigHelpers)
  write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/dsaConfigVersion.cmake"
      VERSION "${dsa_version}" COMPATIBILITY ExactVersion)
  install(FILES "${CMAKE_CURRENT_BINARY_DIR}/dsaConfigVersion.cmake"
          DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/dsa")
endif()
