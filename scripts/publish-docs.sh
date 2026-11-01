#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Commit the built documentation (public/) to the docs branch:
#
#   latest/      the docs of the current commit, replaced on every publish
#   vX.Y.Z/      the docs of a release, written only when the current commit is
#                exactly at tag vX.Y.Z with no local changes; earlier releases are kept
#   index.html   redirects to latest/
#   sitemap.xml  every page and PDF of the branch, if gophermap is installed
#
# Build the docs first (docs/99_index.md), then from the repository root:
#
#   scripts/publish-docs.sh          # commit to the docs branch
#   scripts/publish-docs.sh --push   # commit and push it
#
# The docs branch is checked out in ../orchard-docs, created on first use. Set
# ORCHARD_DOCS_DIR to use another directory and ORCHARD_DOCS_REMOTE (default
# bt_home) for another remote. ORCHARD_DOCS_URL is the address the branch is
# served at, used in the sitemap.
# 
# Requires gophermap in your path: 

set -euo pipefail

cd "$(dirname "$0")/.."

push=false
case "${1:-}" in
--push) push=true ;;
"") ;;
*)
	echo "usage: $0 [--push]" >&2
	exit 2
	;;
esac

dir=${ORCHARD_DOCS_DIR:-../orchard-docs}
remote=${ORCHARD_DOCS_REMOTE:-bt_home}
site=${ORCHARD_DOCS_URL:-https://icpmoles.tngl.io/liborchard}
site=${site%/}
version=$(git describe --tags --always --dirty)
tag=$(git describe --tags --exact-match --match 'v[0-9]*' 2>/dev/null || true)

if [ ! -f public/index.html ]; then
	echo "public/index.html missing: build the docs first (docs/99_index.md)" >&2
	exit 1
fi
if [ -n "$tag" ] && [ "$version" != "$tag" ]; then
	echo "at tag $tag but with local changes: publishing latest/ only" >&2
	tag=
fi

# Check out the docs branch: local, else from the remote, else a new one with no history
if [ ! -e "$dir/.git" ]; then
	if git show-ref --verify --quiet refs/heads/docs; then
		git worktree add "$dir" docs
	elif git ls-remote --exit-code --heads "$remote" docs >/dev/null 2>&1; then
		git fetch "$remote" docs:docs
		git worktree add "$dir" docs
	else
		git worktree add --orphan -b docs "$dir"
	fi
fi
if [ "$(git -C "$dir" symbolic-ref --short HEAD)" != docs ]; then
	echo "$dir is not on the docs branch" >&2
	exit 1
fi

copy() {
	mkdir -p "$dir/$1"
	rsync -a --delete public/ "$dir/$1/"
	echo "public/ -> $dir/$1/"
}

copy latest
if [ -n "$tag" ]; then
	copy "$tag"
fi

# cat >"$dir/index.html" <<'HTML'
# <!DOCTYPE html>
# <meta charset="utf-8">
# <meta http-equiv="refresh" content="0; url=latest/">
# <title>Orchard documentation</title>
# <a href="latest/">Orchard documentation</a>
# HTML

# One sitemap at the root for latest/ and every release. gophermap puts the
# -directory path into the URLs, so it runs inside the branch with "."
if command -v gophermap >/dev/null; then
	(cd "$dir" && gophermap -directory . -allow html -allow pdf -output sitemap.xml "$site")
	echo "sitemap: $dir/sitemap.xml"
else
	echo "gophermap not found: sitemap.xml not updated" >&2
fi

git -C "$dir" add -A
if git -C "$dir" diff --cached --quiet; then
	echo "docs branch already up to date"
else
	git -C "$dir" commit -q -m "Docs for $version"
	echo "committed: Docs for $version"
fi

if $push; then
	git -C "$dir" push "$remote" docs
fi
