#!/bin/sh
# SPDX-License-Identifier: MIT
#
# First step of a weekly build: add the steps in .buildkite/weekly.yml if the
# branch had commits in the last 7 days. A scheduled build of a quiet week
# ends here, green. Builds started by hand (ORCHARD_WEEKLY=1) skip the check.

set -eu

since="7 days ago"

if [ "${BUILDKITE_SOURCE:-}" = schedule ]; then
	# Committer dates: a rebased or amended commit counts as new. Works on a
	# shallow clone too, as HEAD is the newest commit.
	count=$(git rev-list --count --since="$since" HEAD)
	if [ "$count" -eq 0 ]; then
		echo "No commits on ${BUILDKITE_BRANCH:-HEAD} since $since: nothing to check"
		buildkite-agent annotate --style info --context weekly \
			"No commits since $since, weekly checks skipped."
		exit 0
	fi
	echo "$count commits since $since"
fi

buildkite-agent pipeline upload .buildkite/weekly.yml
