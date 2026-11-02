# Test image

Runs both test suites: GoogleTest for the core, the loader, the builder, reporting and
the POSIX port, and Ztest for the Zephyr port and the runtime on the Zephyr kernel.

```sh
docker build -t orchard-tests docker/tests
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests
```

The default command is `scripts/run-tests.sh`, which runs both suites and exits with a
non-zero status if one fails. To run one suite, give the script its name:

```sh
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests scripts/run-tests.sh gtest
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests scripts/run-tests.sh ztest
```

Results are in the working tree: the CMake builds and `ctest` logs in `build/tests`,
`build/tests-time32` (the same suite with a 32-bit clock) and `build/tests-minimal`
(without the optional features), and
twister's logs and reports (`twister.json`, JUnit XML) in `build/twister`. The tests
themselves are described in [scripts](../../scripts/README.md#run-testssh) and
[Running the tests](../../docs/99_index.md#running-the-tests).

## GoogleTest only

The first stage of the Dockerfile, `gtest`, has only the compilers, CMake, Ninja and
GoogleTest: enough for the GoogleTest suite and its other builds (`sanitize`, `clang`,
`m32`), without cloning Zephyr or installing its Python requirements. CI
([.buildkite/pipeline.yml](../../.buildkite/pipeline.yml)) uses it, through
[.buildkite/test-image.sh](../../.buildkite/test-image.sh):

```sh
docker build --target gtest -t orchard-tests-gtest docker/tests
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests-gtest
docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests-gtest scripts/run-tests.sh sanitize clang m32
```

## Stages

| stage | adds | for |
|-------|------|-----|
| `gtest` | compilers, CMake, Ninja, GoogleTest | `gtest`, `sanitize`, `clang`, `m32` |
| `fuzz` | Clang's compiler-rt (`libclang-rt-dev`) | `fuzz` |
| `zephyr` | Zephyr and its Python requirements | the base of the two below |
| `boards` | the Zephyr SDK's ARM toolchain, the `cmsis_6`, `hal_rpi_pico` and `hal_stm32` modules | `boards` |
| `ztest` (default) | nothing | `gtest`, `ztest` |

`docker build --target <stage>` builds one; `.buildkite/test-image.sh -t <stage> <suite>`
builds it and runs the suite, as CI does. The weekly CI build
([.buildkite/weekly.yml](../../.buildkite/weekly.yml)) uses `ztest`, `boards` and `fuzz`.

The `boards` stage installs the minimal Zephyr SDK and only its `arm-zephyr-eabi`
toolchain, checked against the release's `sha256.sum`; the checksums in the Dockerfile
belong to `ZEPHYR_SDK_VERSION` and change with it. The modules come from `west update`
at the revisions Zephyr's `west.yml` pins, and `ZEPHYR_MODULES` lists them.

## What it contains

| tool | used for |
|------|----------|
| GCC, G++, CMake, Ninja | building the library and both suites |
| Clang | the `clang` build |
| `g++-multilib` (x86-64 images only) | the 32-bit `m32` build |
| GoogleTest (`libgtest-dev`) | the GoogleTest suite; its sources in `/usr/src/googletest` for `m32` |
| Zephyr, in `/opt/zephyr` | the Ztest suite, with `ZEPHYR_BASE` pointing to it |
| Zephyr's Python requirements, in `/opt/venv` | Zephyr's build and twister |
| device-tree-compiler | Zephyr's build |
| Zephyr SDK, ARM toolchain only (`boards` stage) | the `boards` builds |
| `libclang-rt-dev` (`fuzz` stage) | libFuzzer and the sanitizer runtimes |

The Ztest suite runs on `native_sim/native/64`, a Zephyr board that is a Linux program.
It builds with the host compiler (`ZEPHYR_TOOLCHAIN_VARIANT=host`), so the image needs no
Zephyr SDK and no Zephyr modules, only Zephyr itself. Orchard is added as the only module
from the mounted repository (`ZEPHYR_MODULES=/src`): `ZEPHYR_EXTRA_MODULES` would be
ignored, as Zephyr reads it only inside a west workspace or with `ZEPHYR_MODULES` set.

## Zephyr version

The image clones one Zephyr tag, set by the build argument `ZEPHYR_VERSION`. The default
is the version the application is built with, v4.5.0-rc2. To test against another one:

```sh
docker build -t orchard-tests --build-arg ZEPHYR_VERSION=v4.4.0 docker/tests
```

Keep the default in step when the application moves to a new Zephyr.

Of Zephyr's Python requirements, the image installs the base and build-test sets, and
`natsort` for twister. It leaves out the run-test set, which adds tools for real
hardware (pyOCD, OpenCV) that `native_sim` does not use.
