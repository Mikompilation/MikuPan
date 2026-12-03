#!/usr/bin/env bash
# Print a release's Additions and Fixes as Markdown.
#
#   release-notes.sh PREVIOUS_TAG [REV]
#
# Each commit after PREVIOUS_TAG up to REV (HEAD by default) that changes what ships is one
# line, under Additions or Fixes; merges and commits that only touch docs, CI or tools are
# left out. The subject decides the section (see is_fix). A "Release-note:" trailer in the
# commit message overrides it:
#
#   Release-note: fix         list it under Fixes
#   Release-note: addition    list it under Additions
#   Release-note: skip        leave it out
#
# With no PREVIOUS_TAG (the first numbered release) there is nothing to list from, so the
# notes say only that.
set -euo pipefail
source "$(dirname "$0")/release-common.sh"

previous=${1-}
rev=${2:-HEAD}
max_lines=200   # per section; a release body is capped at 125,000 characters

if [ -z "$previous" ]; then
    echo "The first numbered release. It replaces the nightly build, whose last build is kept as"
    echo "\`nightly-old\` with its download count. Every release from here on lists what was added"
    echo "and fixed since the one before."
    exit 0
fi

# Subjects here say what changed ("Fix the save screen", "Renderer: never draw into the
# swapchain"), not "feat:"/"fix:". A fix starts with one of these verbs, after an optional
# "Area: " prefix ...
fix_verbs='fix|fixes|correct|repair|restore|resolve|prevent|avoid|stop|revert|undo|handle|guard|clamp|honor|honour|respect|invalidate|preserve|reset|zero-initialize'
# ... or says somewhere that something was wrong, or now isn't.
fix_words="fix|fixes|fixed|fixing|crash|crashes|crashed|crashing|regression|broken|wrong|incorrect|incorrectly|correct|correctly|bug|bugs|glitch|glitches|again|never|not|no longer|instead of|[[:alpha:]]+n't"

is_fix() {
    local subject=$1 rest=$1 found=1
    shopt -s nocasematch
    if [[ $subject =~ ^[[:alnum:]\ /+._-]{1,30}:[[:space:]]+(.*)$ ]]; then
        rest=${BASH_REMATCH[1]}
    fi
    if [[ $rest =~ ^($fix_verbs)([^[:alnum:]_-]|$) ]] ||
        [[ $subject =~ (^|[^[:alnum:]_])($fix_words)([^[:alnum:]_]|$) ]]; then
        found=0
    fi
    shopt -u nocasematch
    return $found
}

# Any line of the message, so it need not sit with Co-Authored-By in the trailer block.
note_line=$'(^|\n)[[:blank:]]*release-note:[[:blank:]]*([[:alpha:]]+)'

# Read first rather than through < <(...): set -e cannot see a failure in there, and a bad
# range would publish as "nothing changed".
log=$(git log --reverse --no-merges --format='%h%x1f%s%x1f%b%x1e' \
    "$previous..$rev" -- "${shipped[@]}")

additions=() fixes=()
declare -A seen=()
while IFS=$'\x1f' read -r -d $'\x1e' sha subject body; do
    sha=${sha#$'\n'}
    subject=${subject%.}
    [ -n "$subject" ] && [ -z "${seen[$subject]+x}" ] || continue
    seen[$subject]=1
    note=''
    shopt -s nocasematch
    [[ $body =~ $note_line ]] && note=${BASH_REMATCH[2],,}
    shopt -u nocasematch
    line="- $subject ($sha)"
    case $note in
        skip|none) ;;
        fix|fixes|fixed) fixes+=("$line") ;;
        addition|additions|add|added|feature) additions+=("$line") ;;
        *) if is_fix "$subject"; then fixes+=("$line"); else additions+=("$line"); fi ;;
    esac
done <<<"$log"

section() {
    local title=$1; shift
    [ $# -gt 0 ] || return 0
    printf '## %s\n\n' "$title"
    printf '%s\n' "${@:1:max_lines}"
    if [ $# -gt "$max_lines" ]; then
        printf -- '- ...and %d more in the full changelog\n' $(($# - max_lines))
    fi
    echo
}

if [ ${#additions[@]} -eq 0 ] && [ ${#fixes[@]} -eq 0 ]; then
    echo "Nothing in the game changed since $previous."
    exit 0
fi
section Additions "${additions[@]}"
section Fixes "${fixes[@]}"
