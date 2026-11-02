# SPDX-License-Identifier: MIT

if(CONFIG_ORCHARD)
  set(ORCHARD_DIR ${CMAKE_CURRENT_LIST_DIR}/..)

  zephyr_include_directories(${ORCHARD_DIR}/include)
  zephyr_library()
  zephyr_library_sources(
    ${ORCHARD_DIR}/src/orchard.c
    ${ORCHARD_DIR}/src/orchard_build.c
    ${ORCHARD_DIR}/src/orchard_json.c
    ${ORCHARD_DIR}/src/orchard_report.c
    ${ORCHARD_DIR}/src/orchard_worker.c
    ${ORCHARD_DIR}/src/node_types.c
    ${ORCHARD_DIR}/src/port_common.c
    ${ORCHARD_DIR}/src/port_zephyr.c
  )
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_BLACKBOARD ${ORCHARD_DIR}/src/orchard_blackboard.c)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_DEMAND ${ORCHARD_DIR}/src/orchard_demand.c)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_MCUMGR ${ORCHARD_DIR}/src/orchard_mgmt.c)
endif()
