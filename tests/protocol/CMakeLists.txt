# SPDX-License-Identifier: MIT
#
# The orchard SMP group end to end on native_sim: tree store, activation, the
# file system hook and commands 0 to 8, driven over a pseudo terminal by run.py.

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(orchard_protocol)

target_sources(app PRIVATE src/main.c)
orchard_catalog(catalog.yaml)
