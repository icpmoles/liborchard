# SPDX-License-Identifier: MIT
#
# Test toolchain: GoogleTest for the core and the POSIX port, and a Zephyr tree
# for the Ztest suite on native_sim. native_sim builds with the host compiler,
# so the default image needs no Zephyr SDK and no Zephyr modules; the boards
# stage adds them.
#
#   docker build -t orchard-tests docker/tests
#   docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests
#   docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests scripts/run-tests.sh ztest
#
# Stages, each usable on its own with --target (CI uses them):
#
#   gtest   GoogleTest suite and its sanitize, clang and m32 builds, without Zephyr
#   fuzz    gtest + Clang's compiler-rt, for scripts/run-tests.sh fuzz
#   boards  Zephyr + the SDK's ARM toolchain and modules, for run-tests.sh boards,
#           and MemBrowse for .buildkite/membrowse.sh
#   ztest   (the default) Zephyr for the Ztest suite on native_sim
#
#   docker build --target gtest -t orchard-tests-gtest docker/tests
#   docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" orchard-tests-gtest
#
# Run from the repository root. Results go to build/tests*, build/twister,
# build/fuzz and build/boards.

FROM ubuntu:26.04 AS gtest

ENV DEBIAN_FRONTEND=noninteractive \
    HOME=/tmp

# clang for the Clang build, multilib for the 32-bit (-m32) build, which only
# exists on x86-64 hosts
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
	clang \
	cmake \
	g++ \
	gcc \
	libgtest-dev \
	ninja-build \
	$(if [ "$(dpkg --print-architecture)" = amd64 ]; then echo g++-multilib; fi) \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /src
CMD ["scripts/run-tests.sh", "gtest"]

FROM gtest AS fuzz

# libFuzzer and the sanitizer runtimes
RUN apt-get update \
 && apt-get install -y --no-install-recommends libclang-rt-dev \
 && rm -rf /var/lib/apt/lists/*

CMD ["scripts/run-tests.sh", "fuzz"]

FROM gtest AS zephyr

# Keep in step with the Zephyr the application is built with
ARG ZEPHYR_VERSION=v4.5.0

RUN apt-get update \
 && apt-get install -y --no-install-recommends \
	ca-certificates \
	device-tree-compiler \
	file \
	git \
	make \
	python3 \
	python3-venv \
 && rm -rf /var/lib/apt/lists/*

RUN git clone --depth 1 --branch "$ZEPHYR_VERSION" \
	https://github.com/zephyrproject-rtos/zephyr.git /opt/zephyr

# Only what building and twister need: the run-test requirements add tools for
# real hardware (pyOCD, OpenCV) that native_sim does not use
RUN python3 -m venv /opt/venv \
 && /opt/venv/bin/pip install --no-cache-dir \
	-r /opt/zephyr/scripts/requirements-base.txt \
	-r /opt/zephyr/scripts/requirements-build-test.txt \
	natsort

ENV ZEPHYR_BASE=/opt/zephyr \
    ZEPHYR_TOOLCHAIN_VARIANT=host \
    PATH=/opt/venv/bin:$PATH

# The source tree is mounted here and may be owned by another user
RUN git config --system --add safe.directory '*'

FROM zephyr AS boards

ARG ZEPHYR_SDK_VERSION=1.0.1

RUN apt-get update \
 && apt-get install -y --no-install-recommends curl xz-utils \
 && rm -rf /var/lib/apt/lists/*

# The minimal SDK and only its ARM toolchain. The checksums are from the
# release's sha256.sum: update them with ZEPHYR_SDK_VERSION.
RUN set -eu; \
    case "$(dpkg --print-architecture)" in \
    amd64) host=x86_64; \
	   sdk_sum=ca9bc0ff66fafca1dac9d592a36d953cf16d096a9d09b1c0357f021cf9f6a7eb; \
	   arm_sum=21b85981cb5a1818d9bc53d82af80f208946ec038b982ff1907287572ed3a634 ;; \
    arm64) host=aarch64; \
	   sdk_sum=d79c5bfc68e679488659bea289a4026e52a64f03338875c8c9c850fff13cee30; \
	   arm_sum=b9805b691f2f0a8926c92694cae378d05ba07b76abca745e216fcc52753cc4d6 ;; \
    *) echo "no Zephyr SDK for $(dpkg --print-architecture)" >&2; exit 1 ;; \
    esac; \
    base=https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v$ZEPHYR_SDK_VERSION; \
    cd /tmp; \
    curl -fsSLo sdk.tar.xz "$base/zephyr-sdk-${ZEPHYR_SDK_VERSION}_linux-${host}_minimal.tar.xz"; \
    curl -fsSLo arm.tar.xz "$base/toolchain_gnu_linux-${host}_arm-zephyr-eabi.tar.xz"; \
    printf '%s  sdk.tar.xz\n%s  arm.tar.xz\n' "$sdk_sum" "$arm_sum" | sha256sum -c -; \
    tar -xf sdk.tar.xz -C /opt; \
    mkdir -p "/opt/zephyr-sdk-$ZEPHYR_SDK_VERSION/gnu"; \
    tar -xf arm.tar.xz -C "/opt/zephyr-sdk-$ZEPHYR_SDK_VERSION/gnu"; \
    rm sdk.tar.xz arm.tar.xz

# The modules the RP2040 and STM32F1 builds need, at the revisions Zephyr's
# west.yml pins
RUN cd /opt \
 && west init -l zephyr \
 && west update --narrow -o=--depth=1 cmsis_6 hal_rpi_pico hal_stm32

ENV ZEPHYR_TOOLCHAIN_VARIANT=zephyr \
    ZEPHYR_SDK_INSTALL_DIR=/opt/zephyr-sdk-$ZEPHYR_SDK_VERSION \
    ZEPHYR_MODULES=/opt/modules/hal/cmsis_6;/opt/modules/hal/rpi_pico;/opt/modules/hal/stm32

# Memory footprint reports of the board builds (.buildkite/membrowse.sh)
ARG MEMBROWSE_VERSION=1.3.3
RUN pip install --no-cache-dir "membrowse==$MEMBROWSE_VERSION"

CMD ["scripts/run-tests.sh", "boards"]

FROM zephyr AS ztest

CMD ["scripts/run-tests.sh"]
