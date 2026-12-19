# RayScout Passive LTE SDR Scanner (built on NoModem receive-only engine, AGPL-3.0-or-later)
# Receive-only cellular scanner: no cellular transmit code is linked (enforced by no_tx.cmake).
cmake_minimum_required(VERSION 3.22)

set(ENV{IDF_COMPONENT_MANAGER} 0)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)

get_filename_component(repo "${CMAKE_CURRENT_LIST_DIR}" ABSOLUTE)
foreach(map "$ENV{HOME}=~" "$ENV{IDF_PATH}=/IDF" "${repo}=.")
  if(NOT map MATCHES "^=")
    idf_build_set_property(COMPILE_OPTIONS "-ffile-prefix-map=${map}" APPEND)
  endif()
endforeach()

project(rayscout_lte_sdr)

add_custom_command(TARGET ${CMAKE_PROJECT_NAME}.elf POST_BUILD
  COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DELF=$<TARGET_FILE:${CMAKE_PROJECT_NAME}.elf>
          -P ${CMAKE_CURRENT_LIST_DIR}/no_tx.cmake)
