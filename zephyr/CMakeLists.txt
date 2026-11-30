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
    ${ORCHARD_DIR}/src/orchard_trace.c
    ${ORCHARD_DIR}/src/orchard_worker.c
    ${ORCHARD_DIR}/src/node_types.c
    ${ORCHARD_DIR}/src/port_common.c
    ${ORCHARD_DIR}/src/port_zephyr.c
  )
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_BLACKBOARD ${ORCHARD_DIR}/src/orchard_blackboard.c)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_DEMAND ${ORCHARD_DIR}/src/orchard_demand.c)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_MATH ${ORCHARD_DIR}/src/orchard_math.c)
  # The SMP group, with its payload codec generated from the protocol's CDDL
  # (src/smp/, scripts/orchard_smp_codegen.py)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_MCUMGR
    ${ORCHARD_DIR}/src/orchard_mgmt.c
    ${ORCHARD_DIR}/src/smp/orchard_smp_req.c
    ${ORCHARD_DIR}/src/smp/orchard_smp_rsp.c
  )
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_STORE ${ORCHARD_DIR}/src/orchard_store.c)
  zephyr_library_sources_ifdef(CONFIG_ORCHARD_WASM
    ${ORCHARD_DIR}/src/orchard_wasm.c
    ${ORCHARD_DIR}/src/orchard_wasm_catalog.c
  )
  # LLEXT leaves: the firmware exports the ARM EABI helpers their code calls
  if(CONFIG_ORCHARD_LLEXT AND CONFIG_ARM)
    zephyr_library_sources(${ORCHARD_DIR}/src/orchard_llext_aeabi.c)
  endif()
  # native_sim: executable host memory for AOT modules (orchard_wasm_host.c)
  if(CONFIG_ORCHARD_WASM_AOT AND CONFIG_ARCH_POSIX)
    target_sources(native_simulator INTERFACE ${ORCHARD_DIR}/src/orchard_wasm_host.c)
  endif()

  # orchard_llext_leaf(<name> SOURCE <leaf.c|.cpp> [WASM <leaf.wasm>] [ID <id>] [OUTPUT <file>]):
  # build a leaf (wasm/orchard_leaf.h) as machine code for this firmware, a loadable extension
  # (CONFIG_ORCHARD_LLEXT), and pack it into the leaf file <name>.leaf (protocol §4.9.1) with
  # its source and, given WASM, the bytecode of the same leaf for hosts. Default output:
  # ${CMAKE_BINARY_DIR}/leaves/<name>.leaf. Upload it into the leaves directory.
  function(orchard_llext_leaf name)
    cmake_parse_arguments(PARSE_ARGV 1 OL "" "SOURCE;WASM;ID;OUTPUT" "")
    if(NOT CONFIG_ORCHARD_LLEXT)
      message(FATAL_ERROR "orchard_llext_leaf(${name}): needs CONFIG_ORCHARD_LLEXT")
    endif()
    get_filename_component(orchard ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.. ABSOLUTE)
    get_filename_component(source ${OL_SOURCE} ABSOLUTE)
    set(dir ${CMAKE_BINARY_DIR}/leaves)
    set(ext ${dir}/${name}.llext)
    if(NOT OL_OUTPUT)
      set(OL_OUTPUT ${dir}/${name}.leaf)
    endif()
    add_llext_target(orchard_llext_${name} OUTPUT ${ext} SOURCES ${source})
    llext_include_directories(orchard_llext_${name} ${orchard}/wasm)
    set(script ${orchard}/scripts/orchard_leaf.py)
    set(args pack)
    set(deps ${ext} ${source} ${script})
    if(OL_WASM)
      get_filename_component(wasm ${OL_WASM} ABSOLUTE)
      list(APPEND args ${wasm})
      list(APPEND deps ${wasm})
    endif()
    set(board ${BOARD})
    if(BOARD_QUALIFIERS)
      string(REGEX REPLACE "^/" "" qualifiers "${BOARD_QUALIFIERS}")
      set(board ${BOARD}/${qualifiers})
    endif()
    list(APPEND args --llext ${ext} --source ${source} --name ${name}
         --target "llext ${board}" -o ${OL_OUTPUT})
    if(OL_ID)
      list(APPEND args --id ${OL_ID})
    endif()
    add_custom_command(
      OUTPUT ${OL_OUTPUT}
      COMMAND ${PYTHON_EXECUTABLE} ${script} ${args}
      DEPENDS ${deps} orchard_llext_${name}
      COMMENT "Packing the leaf file ${name}.leaf"
      VERBATIM
    )
    add_custom_target(orchard_leaf_${name} ALL DEPENDS ${OL_OUTPUT})
  endfunction()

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
