#!/bin/bash
# Checks the tree of the next commit on the WSL file system. The tree is the tree of HEAD of the
# repository, with the listed working-tree files laid over it, and the repository's third-party
# sources, except the trees pinned at earlier commits (third_party/*-at-*), which only the builds
# that name them use. The check reads the pinned trees from the repository through
# ZEPHYR_TREE_ROOT, which this script sets to the repository's third_party/ unless the caller sets
# it. The full project check runs there, and its log is copied to
# build/check-<label>.log in the repository. Each label keeps one tree, which is updated in place,
# so that the build of a later check rebuilds only what changed. Files that the previous check of
# the label had and the new tree does not are removed.
#
# The last line of the log is "BASE=<commit> FILES=<files> SECONDS=<n> CHECK_EXIT=<code>".
#
# Usage: check-commit-tree.sh <repository path in WSL> <label> [<path relative to the repository>...]
set -u
src="$1"
label="$2"
shift 2
dst="$HOME/check-trees/$label"
manifest="$dst/.manifest"
mkdir -p "$dst"
commit=$(git -C "$src" rev-parse --short HEAD)

# The files of the new tree, one path per line: the tree of the commit, the third-party sources and
# the listed files. The walk prunes the pinned trees and the Git directories, so it never enters them.
{
    git -C "$src" ls-tree -r --name-only "$commit"
    (cd "$src" && find third_party \( -path 'third_party/*-at-*' -o \( -type d -name .git \) \) -prune -o -type f -print)
    for file in "$@"; do
        printf '%s\n' "$file"
    done
} | sort -u > "$dst/.manifest.new"

# Removes the files of the previous tree that the new tree does not have, then empty directories.
if [ -f "$manifest" ]; then
    comm -23 "$manifest" "$dst/.manifest.new" | while IFS= read -r stale; do
        rm -f "$dst/$stale"
    done
    find "$dst" -mindepth 1 -type d -empty -not -path "$dst/build*" -delete 2>/dev/null
fi
mv "$dst/.manifest.new" "$manifest"

git -C "$src" archive "$commit" | tar -C "$dst" -xf -
tar -C "$src" --exclude='*/.git' --exclude='third_party/*-at-*' -cf - third_party | tar -C "$dst" -xf -
# Tracked files that the working tree has deleted are removed too, so the tree is the one the commit makes.
git -C "$src" ls-files --deleted | while IFS= read -r deleted; do
    rm -f "$dst/$deleted"
done
# A listed submodule path brings its checked-out files, without its Git directory.
if [ $# -gt 0 ]; then
    tar -C "$src" --exclude='*/.git' -cf - "$@" | tar -C "$dst" -xf -
fi

# The pinned trees are not copied, so the zephyr_prefix_trees step reads them from the repository.
export ZEPHYR_TREE_ROOT="${ZEPHYR_TREE_ROOT:-$(cd "$src" && pwd)/third_party}"
cd "$dst" || exit 2
start=$(date +%s)
bash scripts/check.sh > "check-$label.log" 2>&1
code=$?
end=$(date +%s)
echo "BASE=$commit FILES=$* SECONDS=$((end - start)) CHECK_EXIT=$code" >> "check-$label.log"
mkdir -p "$src/build"
cp "check-$label.log" "$src/build/check-$label.log"
grep -E "^=== passed|^=== failed|tests passed|Total Test time" "check-$label.log"
grep -E "error:|FAILED|Failed|warning:" "check-$label.log" | head -n 10
tail -n 1 "check-$label.log"
