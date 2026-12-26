#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
set -euo pipefail

sync_board=false
if [[ ${1:-} == --sync-board-files ]]; then
    sync_board=true
    shift
fi
if [[ $# != 1 ]]; then
    printf 'Usage: %s [--sync-board-files] ANDROID_ROOT\n' "$0" >&2
    exit 2
fi

port=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
android=$(realpath -e -- "$1")
if [[ ! -f "$android/build/envsetup.sh" || ! -d "$android/.repo" ]]; then
    printf 'Run repo init and repo sync with the pinned manifest first.\n' >&2
    exit 1
fi

kernel="$android/kernel/cat/s22flip"
if [[ ! -e "$kernel/.git" ]]; then
    kernel_commit=$(awk '$1 == "kernel/cat/s22flip" { print $2 }' "$port/patches/series.tsv")
    if [[ -z "$kernel_commit" ]]; then
        printf 'Missing kernel/cat/s22flip entry in patches/series.tsv.\n' >&2
        exit 1
    fi
    git init -q "$kernel"
    git -C "$kernel" remote add origin https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git
    git -C "$kernel" fetch --depth=1 origin "$kernel_commit"
    git -C "$kernel" checkout --detach "$kernel_commit"
fi

test -s "$port/patches/series.tsv" || {
    printf 'Missing or empty patches/series.tsv.\n' >&2
    exit 1
}

pending=()
while IFS=$'\t' read -r project revision patch; do
    [[ -z "$project" || "$project" == \#* ]] && continue
    checkout="$android/$project"
    head=$(git -C "$checkout" rev-parse HEAD)
    if ! git -C "$checkout" merge-base --is-ancestor "$revision" "$head"; then
        printf '%s requires base commit %s in its history.\n' "$project" "$revision" >&2
        exit 1
    fi
    if reverse_err=$(git -C "$checkout" apply --reverse --check "$port/$patch" 2>&1); then
        if [[ "$head" != "$revision" ]]; then
            printf '%s already contains %s on %s (base %s).\n' "$project" "$patch" "$head" "$revision"
        fi
        continue
    fi
    if [[ "$head" != "$revision" ]]; then
        printf '%s is ahead of %s and does not contain %s.\n%s\n' "$project" "$revision" "$patch" "$reverse_err" >&2
        exit 1
    fi
    git -C "$checkout" apply --whitespace=nowarn --check "$port/$patch"
    pending+=("$project" "$patch")
done < "$port/patches/series.tsv"

while IFS= read -r -d '' file; do
    source="$port/$file"
    dest="$android/$file"
    if [[ -e "$dest" || -L "$dest" ]]; then
        if ! cmp -s -- "$source" "$dest"; then
            if ! "$sync_board"; then
                printf 'Board file differs: %s. Use --sync-board-files to copy the port version.\n' "$file" >&2
                exit 1
            fi
            cp -p --remove-destination -- "$source" "$dest"
        fi
    else
        mkdir -p -- "$(dirname -- "$dest")"
        cp -p -- "$source" "$dest"
    fi
done < <(git -C "$port" ls-files -z --cached --others --exclude-standard -- device/cat/s22flip)

for ((index = 0; index < ${#pending[@]}; index += 2)); do
    git -C "$android/${pending[index]}" apply --whitespace=nowarn "$port/${pending[index+1]}"
done

printf 'Cat S22 Flip source tree ready in %s\n' "$android"
