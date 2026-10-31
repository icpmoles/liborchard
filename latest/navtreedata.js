/*
 @licstart  The following is the entire license notice for the JavaScript code in this file.

 The MIT License (MIT)

 Copyright (C) 1997-2020 by Dimitri van Heesch

 Permission is hereby granted, free of charge, to any person obtaining a copy of this software
 and associated documentation files (the "Software"), to deal in the Software without restriction,
 including without limitation the rights to use, copy, modify, merge, publish, distribute,
 sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
 furnished to do so, subject to the following conditions:

 The above copyright notice and this permission notice shall be included in all copies or
 substantial portions of the Software.

 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
 BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
 DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 @licend  The above is the entire license notice for the JavaScript code in this file
*/
var NAVTREE =
[
  [ "liborchard", "index.html", [
    [ "Orchard", "index.html", null ],
    [ "Orchard documentation", "md_docs_2README.html", [
      [ "Examples", "md_docs_2README.html#docs_README_examples", null ],
      [ "Running the tests", "md_docs_2README.html#docs_README_running-the-tests", null ],
      [ "Building the documentation", "md_docs_2README.html#docs_README_building-the-documentation", null ]
    ] ],
    [ "Introduction", "md_docs_2introduction.html", [
      [ "Repository layout", "md_docs_2introduction.html#docs_introduction_repository-layout", null ],
      [ "Node types", "md_docs_2introduction.html#docs_introduction_node-types", null ],
      [ "Usage", "md_docs_2introduction.html#docs_introduction_usage", null ],
      [ "Zephyr", "md_docs_2introduction.html#docs_introduction_zephyr", null ],
      [ "POSIX", "md_docs_2introduction.html#docs_introduction_posix", null ]
    ] ],
    [ "C API", "md_docs_2api.html", [
      [ "Setting up a tree", "md_docs_2api.html#docs_api_setting-up-a-tree", [
        [ "Clock width", "md_docs_2api.html#docs_api_clock-width", null ]
      ] ],
      [ "Loading", "md_docs_2api.html#docs_api_loading", null ],
      [ "Building a tree in code", "md_docs_2api.html#docs_api_building-a-tree-in-code", null ],
      [ "Ticking", "md_docs_2api.html#docs_api_ticking", null ],
      [ "Writing leaves", "md_docs_2api.html#docs_api_writing-leaves", null ],
      [ "Reporting", "md_docs_2api.html#docs_api_reporting", null ],
      [ "Threads", "md_docs_2api.html#docs_api_threads", null ],
      [ "Using from C++", "md_docs_2api.html#docs_api_using-from-c", [
        [ "Trees checked by the compiler", "md_docs_2api.html#docs_api_trees-checked-by-the-compiler", null ],
        [ "The Tree class", "md_docs_2api.html#docs_api_the-tree-class", null ],
        [ "Member functions as leaves", "md_docs_2api.html#docs_api_member-functions-as-leaves", null ],
        [ "Without orchard.hpp", "md_docs_2api.html#docs_api_without-orchardhpp", null ]
      ] ],
      [ "Stack and memory", "md_docs_2api.html#docs_api_stack-and-memory", null ]
    ] ],
    [ "Platforms", "md_docs_2porting.html", [
      [ "What the port is for", "md_docs_2porting.html#docs_porting_what-the-port-is-for", null ],
      [ "Zephyr", "md_docs_2porting.html#docs_porting_zephyr", null ],
      [ "POSIX (Linux, QNX)", "md_docs_2porting.html#docs_porting_posix-linux-qnx", [
        [ "QNX", "md_docs_2porting.html#docs_porting_qnx", null ]
      ] ],
      [ "Adding a port", "md_docs_2porting.html#docs_porting_adding-a-port", null ]
    ] ],
    [ "SMP (MCUmgr) group", "md_docs_2smp.html", [
      [ "Commands", "md_docs_2smp.html#docs_smp_commands", [
        [ "0: tree (read)", "md_docs_2smp.html#docs_smp_0-tree-read", null ],
        [ "1: status (read)", "md_docs_2smp.html#docs_smp_1-status-read", null ],
        [ "2: reload (write)", "md_docs_2smp.html#docs_smp_2-reload-write", null ]
      ] ],
      [ "Errors", "md_docs_2smp.html#docs_smp_errors", null ],
      [ "Host tools", "md_docs_2smp.html#docs_smp_host-tools", null ]
    ] ],
    [ "Tree format", "md_docs_2tree-format.html", [
      [ "Status", "md_docs_2tree-format.html#docs_tree_format_status", null ],
      [ "Node types", "md_docs_2tree-format.html#docs_tree_format_node-types", [
        [ "Reading the figures", "md_docs_2tree-format.html#docs_tree_format_reading-the-figures", null ],
        [ "sequence", "md_docs_2tree-format.html#docs_tree_format_sequence", null ],
        [ "fallback", "md_docs_2tree-format.html#docs_tree_format_fallback", null ],
        [ "reactive_sequence", "md_docs_2tree-format.html#docs_tree_format_reactive_sequence", null ],
        [ "reactive_fallback", "md_docs_2tree-format.html#docs_tree_format_reactive_fallback", null ],
        [ "Halting", "md_docs_2tree-format.html#docs_tree_format_halting", null ],
        [ "invert", "md_docs_2tree-format.html#docs_tree_format_invert", null ],
        [ "wait", "md_docs_2tree-format.html#docs_tree_format_wait", null ],
        [ "action, condition", "md_docs_2tree-format.html#docs_tree_format_action-condition", null ]
      ] ],
      [ "Values", "md_docs_2tree-format.html#docs_tree_format_values", null ],
      [ "Errors", "md_docs_2tree-format.html#docs_tree_format_errors", null ],
      [ "Worked example", "md_docs_2tree-format.html#docs_tree_format_worked-example", null ],
      [ "Drawing a tree", "md_docs_2tree-format.html#docs_tree_format_drawing-a-tree", [
        [ "In Doxygen documentation", "md_docs_2tree-format.html#docs_tree_format_in-doxygen-documentation", null ],
        [ "In Sphinx documentation", "md_docs_2tree-format.html#docs_tree_format_in-sphinx-documentation", null ]
      ] ]
    ] ],
    [ "Zephyr example", "md_examples_2zephyr_2README.html", [
      [ "Build and flash", "md_examples_2zephyr_2README.html#examples_zephyr_README_build-and-flash", null ],
      [ "Wiring (Raspberry Pi Pico)", "md_examples_2zephyr_2README.html#examples_zephyr_README_wiring-raspberry-pi-pico", null ],
      [ "Wiring (STM32 blue pill)", "md_examples_2zephyr_2README.html#examples_zephyr_README_wiring-stm32-blue-pill", null ],
      [ "Other boards", "md_examples_2zephyr_2README.html#examples_zephyr_README_other-boards", null ],
      [ "What it does", "md_examples_2zephyr_2README.html#examples_zephyr_README_what-it-does", null ],
      [ "Shell", "md_examples_2zephyr_2README.html#examples_zephyr_README_shell", null ],
      [ "Building the tree in C instead", "md_examples_2zephyr_2README.html#examples_zephyr_README_building-the-tree-in-c-instead", null ],
      [ "Loading from a file instead", "md_examples_2zephyr_2README.html#examples_zephyr_README_loading-from-a-file-instead", null ]
    ] ],
    [ "POSIX example", "md_examples_2posix_2README.html", [
      [ "Build and run", "md_examples_2posix_2README.html#examples_posix_README_build-and-run", null ],
      [ "Commands", "md_examples_2posix_2README.html#examples_posix_README_commands", null ],
      [ "What it does", "md_examples_2posix_2README.html#examples_posix_README_what-it-does", null ],
      [ "How it works", "md_examples_2posix_2README.html#examples_posix_README_how-it-works", null ],
      [ "Building the tree in C instead", "md_examples_2posix_2README.html#examples_posix_README_building-the-tree-in-c-instead", null ]
    ] ],
    [ "C++ example", "md_examples_2cpp_2README.html", [
      [ "Build and run", "md_examples_2cpp_2README.html#examples_cpp_README_build-and-run", null ],
      [ "How it works", "md_examples_2cpp_2README.html#examples_cpp_README_how-it-works", null ]
    ] ],
    [ "Example tree in C", "md_examples_2common_2README.html", [
      [ "Why build a tree in C", "md_examples_2common_2README.html#examples_common_README_why-build-a-tree-in-c", null ],
      [ "Reading the code", "md_examples_2common_2README.html#examples_common_README_reading-the-code", null ]
    ] ],
    [ "Scripts", "md_scripts_2README.html", [
      [ "run-tests.sh", "md_scripts_2README.html#scripts_README_run-testssh", null ],
      [ "orchard_tree.py", "md_scripts_2README.html#scripts_README_orchard_treepy", null ],
      [ "doxygen_orchard.py", "md_scripts_2README.html#scripts_README_doxygen_orchardpy", null ],
      [ "sphinx_orchard.py", "md_scripts_2README.html#scripts_README_sphinx_orchardpy", null ],
      [ "publish-docs.sh", "md_scripts_2README.html#scripts_README_publish-docssh", null ]
    ] ],
    [ "Containers", "md_docker_2README.html", null ],
    [ "Documentation image", "md_docker_2docs_2README.html", [
      [ "What it contains", "md_docker_2docs_2README.html#docker_docs_README_what-it-contains", null ],
      [ "Notes", "md_docker_2docs_2README.html#docker_docs_README_notes", null ]
    ] ],
    [ "Test image", "md_docker_2tests_2README.html", [
      [ "GoogleTest only", "md_docker_2tests_2README.html#docker_tests_README_googletest-only", null ],
      [ "Stages", "md_docker_2tests_2README.html#docker_tests_README_stages", null ],
      [ "What it contains", "md_docker_2tests_2README.html#docker_tests_README_what-it-contains", null ],
      [ "Zephyr version", "md_docker_2tests_2README.html#docker_tests_README_zephyr-version", null ]
    ] ],
    [ "Changelog", "md_changelogs.html", [
      [ "<a href=\"https://tangled.org/icpmol.es/orchard\">Unreleased</a>", "md_changelogs.html#changelogs_unreleased", [
        [ "Added", "md_changelogs.html#changelogs_added", null ],
        [ "Changed", "md_changelogs.html#changelogs_changed", null ],
        [ "Fixed", "md_changelogs.html#changelogs_fixed", null ]
      ] ],
      [ "<a href=\"https://tangled.org/icpmol.es/orchard/tree/v0.1.0\">0.1.0</a> - 2026-10-29", "md_changelogs.html#changelogs_010---2026-10-29", [
        [ "Runtime", "md_changelogs.html#changelogs_runtime", null ],
        [ "Loading and building trees", "md_changelogs.html#changelogs_loading-and-building-trees", null ],
        [ "Reporting", "md_changelogs.html#changelogs_reporting", null ],
        [ "Platforms", "md_changelogs.html#changelogs_platforms", null ],
        [ "Zephyr MCUmgr (SMP) group", "md_changelogs.html#changelogs_zephyr-mcumgr-smp-group", null ],
        [ "Examples", "md_changelogs.html#changelogs_examples", null ],
        [ "Tools", "md_changelogs.html#changelogs_tools", null ],
        [ "Documentation", "md_changelogs.html#changelogs_documentation", null ],
        [ "License", "md_changelogs.html#changelogs_license", null ]
      ] ]
    ] ],
    [ "Data Structures", "annotated.html", [
      [ "Data Structures", "annotated.html", "annotated_dup" ],
      [ "Data Structure Index", "classes.html", null ],
      [ "Data Fields", "functions.html", [
        [ "All", "functions.html", null ],
        [ "Functions", "functions_func.html", null ],
        [ "Variables", "functions_vars.html", null ]
      ] ]
    ] ],
    [ "Files", "files.html", [
      [ "File List", "files.html", "files_dup" ],
      [ "Globals", "globals.html", [
        [ "All", "globals.html", null ],
        [ "Functions", "globals_func.html", null ],
        [ "Typedefs", "globals_type.html", null ],
        [ "Enumerations", "globals_enum.html", null ],
        [ "Enumerator", "globals_eval.html", null ],
        [ "Macros", "globals_defs.html", null ]
      ] ]
    ] ],
    [ "Examples", "examples.html", "examples" ],
    [ "PDF version", "orchard.pdf", null ]
  ] ]
];

var NAVTREEINDEX =
[
"annotated.html",
"structorchard__node.html#a01cd426b7c26a57940745bc08043dd32"
];

var SYNCONMSG = 'click to disable panel synchronization';
var SYNCOFFMSG = 'click to enable panel synchronization';
var LISTOFALLMEMBERS = 'List of all members';