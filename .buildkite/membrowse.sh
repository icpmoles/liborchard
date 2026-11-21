#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Memory footprint report of each board build in build/boards (scripts/run-tests.sh
# boards) with MemBrowse (https://membrowse.com), one MemBrowse target per build
# directory (example-time32, blink_naive-stm32_min_dev, ...):
#
#   .buildkite/membrowse.sh
#
# Runs in the boards stage of docker/tests/Dockerfile, which has MemBrowse; on
# the host it runs itself there (the image must exist: .buildkite/test-image.sh
# -t boards builds it). Each report is printed and saved as
# build/boards/<name>/membrowse.json.
#
# With a MemBrowse API key the reports are uploaded too: MEMBROWSE_API_KEY, or
# the Buildkite secret of that name. Without one nothing is uploaded, and the
# step still passes. An upload fails the step on a MemBrowse budget alert.

set -eu

cd "$(dirname "$0")/.."

if ! command -v membrowse >/dev/null 2>&1; then
	if [ -z "${MEMBROWSE_API_KEY:-}" ] && command -v buildkite-agent >/dev/null 2>&1; then
		MEMBROWSE_API_KEY=$(buildkite-agent secret get MEMBROWSE_API_KEY 2>/dev/null) || true
	fi
	export MEMBROWSE_API_KEY
	exec docker run --rm -u "$(id -u):$(id -g)" -v "$PWD:/src" \
		-e MEMBROWSE_API_KEY -e BUILDKITE_BRANCH -e BUILDKITE_COMMIT \
		orchard-tests-boards .buildkite/membrowse.sh
fi

# A Buildkite checkout is a detached HEAD: the branch comes from the agent
set --
if [ -n "${MEMBROWSE_API_KEY:-}" ]; then
	set -- --upload --api-key "$MEMBROWSE_API_KEY" --default-branch main
	if [ -n "${BUILDKITE_BRANCH:-}" ]; then
		set -- "$@" --branch-name "$BUILDKITE_BRANCH"
	fi
	if [ -n "${BUILDKITE_COMMIT:-}" ] && [ "$BUILDKITE_COMMIT" != HEAD ]; then
		set -- "$@" --commit-sha "$BUILDKITE_COMMIT"
	fi
else
	echo "No MEMBROWSE_API_KEY: reports are not uploaded"
fi

found=
for dir in build/boards/*/; do
	dir=${dir%/}
	elf=$dir/zephyr/zephyr.elf
	[ -f "$elf" ] || continue
	found=1
	name=$(basename "$dir")
	echo "--- MemBrowse: $name"
	# linker.cmd: the linker script as Zephyr preprocessed it for this board
	membrowse report "$elf" "$dir/zephyr/linker.cmd" --map-file "$dir/zephyr/zephyr.map" \
		--source-root "$PWD" --target-name "$name" --json-file "$dir/membrowse.json" "$@"
done

if [ -z "$found" ]; then
	echo "No board builds in build/boards: run scripts/run-tests.sh boards first" >&2
	exit 1
fi
