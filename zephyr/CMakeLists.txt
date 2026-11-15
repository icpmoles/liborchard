# SPDX-License-Identifier: MIT

if(CONFIG_ORCHARD)
  set(ORCHARD_DIR ${CMAKE_CURRENT_LIST_DIR}/..)

  zephyr_include_directories(${ORCHARD_DIR}/include)
  zephyr_library()
  zephyr_library_sources(
    ${ORCHARD_DIR}/src/orchard.c
    ${ORCHARD_DIR}/src/orchard_build.c
    ${ORCHARD_DIR}/src/orchard_cbor.c
    ${ORCHARD_DIR}/src/orchard_json.c
    ${ORCHARD_DIR}/src/orchard_report.c
    ${ORCHARD_DIR}/src/orchard_worker.c
    ${ORCHARD_DIR}/src/node_types.c
    ${ORCHARD_DIR}/src/port_common.c
    ${ORCHARD_DIR}/src/port_zephyr.c
  )
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_BLACKBOARD ${ORCHARD_DIR}/src/orchard_blackboard.c)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_DEMAND ${ORCHARD_DIR}/src/orchard_demand.c)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_MATH ${ORCHARD_DIR}/src/orchard_math.c)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_MCUMGR ${ORCHARD_DIR}/src/orchard_mgmt.c)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_STORE ${ORCHARD_DIR}/src/orchard_store.c)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_WASM
    ${ORCHARD_DIR}/src/orchard_wasm.c
    ${ORCHARD_DIR}/src/orchard_wasm_catalog.c
  )
  # native_sim: executable host memory for AOT modules (orchard_wasm_host.c)
  if(CONFIG_ORCHARD_WASM_AOT AND CONFIG_ARCH_POSIX)
    target_sources(native_simulator INTERFACE ${ORCHARD_DIR}/src/orchard_wasm_host.c)
  endif()

  # orchard_catalog(<description.yaml>): generate the application's catalog
  # (protocol §4.8) from the description, the devicetree and Kconfig. Adds
  # app_catalog.c to the app, puts app_catalog.h on its include path and
  # writes zephyr/catalog.cbor next to the image.
  function(orchard_catalog description)
    get_filename_component(description ${description} ABSOLUTE)
    set(script ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../scripts/orchard_catalog.py)
    set(out_dir ${CMAKE_BINARY_DIR}/orchard)
    set(out_cbor ${CMAKE_BINARY_DIR}/zephyr/catalog.cbor)
    # rpi_pico/rp2040/mcuboot: BOARD_QUALIFIERS has no leading "/" in every version
    set(board ${BOARD})
    if(BOARD_QUALIFIERS)
      string(REGEX REPLACE "^/" "" qualifiers "${BOARD_QUALIFIERS}")
      set(board ${BOARD}/${qualifiers})
    endif()
    add_custom_command(
      OUTPUT ${out_dir}/app_catalog.c ${out_dir}/app_catalog.h ${out_cbor}
      COMMAND ${CMAKE_COMMAND} -E env
              PYTHONPATH=${ZEPHYR_BASE}/scripts/dts/python-devicetree/src
              ${PYTHON_EXECUTABLE} ${script}
              --description ${description}
              --edt-pickle ${EDT_PICKLE}
              --config ${DOTCONFIG}
              --app ${PROJECT_NAME}
              --version=${APP_VERSION_STRING}
              --os-version=${KERNEL_VERSION_STRING}
              --board=${board}
              --out-dir ${out_dir}
              --out-cbor ${out_cbor}
      DEPENDS ${description} ${script} ${EDT_PICKLE} ${DOTCONFIG}
      COMMENT "Generating the orchard catalog"
      VERBATIM
    )
    target_sources(app PRIVATE ${out_dir}/app_catalog.c)
    target_include_directories(app PRIVATE ${out_dir})
  endfunction()
endif()
