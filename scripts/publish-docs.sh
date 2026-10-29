#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Commit the built documentation (public/) to the docs branch:
#
#   latest/      the docs of the current commit, replaced on every publish
#   vX.Y.Z/      the docs of a release, written only when the current commit is
#                exactly at tag vX.Y.Z with no local changes; earlier releases are kept
#   index.html   redirects to latest/
#   sitemap.xml  index of the sitemaps of latest/ and every release
#
# Doxygen writes sitemap.xml with SITEMAP_URL from the Doxyfile, the root of the
# site. Each copy's sitemap is rewritten to the directory it is published in.
#
# Build the docs first (docs/README.md), then from the repository root:
#
#   scripts/publish-docs.sh          # commit to the docs branch
#   scripts/publish-docs.sh --push   # commit and push it
#
# The docs branch is checked out in ../orchard-docs, created on first use. Set
# ORCHARD_DOCS_DIR to use another directory and ORCHARD_DOCS_REMOTE (default
# bt_home) for another remote.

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
site=$(sed -n 's/^SITEMAP_URL *= *//p' Doxyfile)
site=${site%/}
version=$(git describe --tags --always --dirty)
tag=$(git describe --tags --exact-match --match 'v[0-9]*' 2>/dev/null || true)

if [ ! -f public/index.html ]; then
	echo "public/index.html missing: build the docs first (docs/README.md)" >&2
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
	if [ -n "$site" ] && [ -f "$dir/$1/sitemap.xml" ]; then
		sed -i "s|<loc>$site/|<loc>$site/$1/|" "$dir/$1/sitemap.xml"
	fi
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

# A sitemap only covers its own directory, so the root lists them all
if [ -n "$site" ]; then
	{
		echo '<?xml version="1.0" encoding="UTF-8"?>'
		echo '<sitemapindex xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">'
		for map in "$dir"/*/sitemap.xml; do
			[ -f "$map" ] || continue
			sub=${map#"$dir"/}
			echo "  <sitemap><loc>$site/$sub</loc></sitemap>"
		done
		echo '</sitemapindex>'
	} >"$dir/sitemap.xml"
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
