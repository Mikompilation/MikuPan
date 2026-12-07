#!/usr/bin/env bash
# Print the next release as "key=value" lines for $GITHUB_OUTPUT.
#
#   next-version.sh [--bump patch|minor|major] [--version X.Y.Z[-label]] [--if-changed]
#
# The last release is the highest vMAJOR.MINOR.PATCH tag in the repository; without one the
# count starts from 0.0.0. --bump raises one part of it (patch by default). --version skips
# the count and releases exactly that number instead: X.Y.Z (X.Y means X.Y.0), or
# X.Y.Z-label such as 1.0.0-rc.1 for a pre-release, which the count then ignores. With
# --if-changed the answer is release=false when nothing that ships differs from the last
# release, so a docs or CI push does not use up a number.
#
# Prints release, version, tag, previous (the release the notes start from; empty for the
# first one), prerelease, and latest (whether GitHub should show it as the latest release).
# Errors go to stderr: stdout is the output file.
set -euo pipefail
source "$(dirname "$0")/release-common.sh"

usage="Usage: next-version.sh [--bump patch|minor|major] [--version X.Y.Z[-label]] [--if-changed]"
bump=patch forced='' only_if_changed=false
while [ $# -gt 0 ]; do
    case $1 in
        --bump) bump=${2:?$usage}; shift 2 ;;
        --version) forced=${2:?$usage}; shift 2 ;;
        --if-changed) only_if_changed=true; shift ;;
        *) echo "$usage" >&2; exit 2 ;;
    esac
done

last=$(stable_tags | tail -n1)
IFS=. read -r major minor patch <<<"${last#v}"
major=${major:-0} minor=${minor:-0} patch=${patch:-0}

if [ -n "$forced" ]; then
    version=${forced#[vV]}
    if [[ $version =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$ ]]; then
        version=$version.0
    fi
    if ! [[ $version =~ ^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)(-[0-9A-Za-z-]+(\.[0-9A-Za-z-]+)*)?$ ]]; then
        echo "::error::'$forced' is not a version. Use MAJOR.MINOR.PATCH such as 1.0.0, or 1.0.0-rc.1 for a pre-release." >&2
        exit 1
    fi
else
    case $bump in
        major) major=$((major + 1)) minor=0 patch=0 ;;
        minor) minor=$((minor + 1)) patch=0 ;;
        patch) patch=$((patch + 1)) ;;
        *) echo "$usage" >&2; exit 2 ;;
    esac
    version=$major.$minor.$patch
fi
tag=v$version
core=v${version%%-*}

if git rev-parse -q --verify "refs/tags/$tag" >/dev/null; then
    echo "::error::$tag is already released. Pick another version, or delete that release and its tag to publish it again." >&2
    exit 1
fi

# The notes run from the highest release below this one, which for a count is the last.
# awk reads to the end (sort -u leaves one match): exiting early could kill sort mid-write.
previous=$( { stable_tags; echo "$core"; } | sort -uV |
    awk -v core="$core" '$0 == core { print prev } { prev = $0 }')

prerelease=false
[[ $version == *-* ]] && prerelease=true

# Only the highest release is the latest: a forced lower number or a pre-release is not.
latest=true
if [ "$prerelease" = true ]; then
    latest=false
elif [ -n "$last" ] && [ "$(printf '%s\n' "$last" "$tag" | sort -V | tail -n1)" != "$tag" ]; then
    latest=false
    echo "::warning::$tag is below the last release $last, so $last stays the latest." >&2
fi

release=true
if [ "$only_if_changed" = true ] && [ -n "$last" ] &&
    git diff --quiet "$last" HEAD -- "${shipped[@]}"; then
    release=false
fi

echo "release=$release"
echo "version=$version"
echo "tag=$tag"
echo "previous=$previous"
echo "prerelease=$prerelease"
echo "latest=$latest"
