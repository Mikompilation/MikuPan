# Shared by next-version.sh and release-notes.sh; sourced, not run.

# What ends up in a build; everything else in the repository is docs, CI and reversing tools.
shipped=(CMakeLists.txt cmake extern resources sdk src iop_orig vu1)

# The releases, oldest first: vMAJOR.MINOR.PATCH tags only. Pre-releases (v1.0.0-rc.1) and
# the old rolling "nightly" tag are not counted from.
stable_tags() {
    git tag --list 'v*' |
        { grep -E '^v(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$' || true; } |
        sort -V
}
