#!/usr/bin/env bash
# Run the host-side test suite. Mirrors the GitHub Actions "host-tests" job.
#
#   scripts/test.sh
#
# Requires Node.js (>= 22.13 for storefront tests), Python 3 and, for the
# docs drift check, the "markdown" Python package. Firmware builds are not
# run here; see .github/workflows/ci.yml for those jobs.

set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/.." && pwd)"

fail=0
step() { printf '\n== %s ==\n' "$*"; }

step "JavaScript syntax"
while IFS= read -r -d '' f; do
    node --check "$f" || fail=1
done < <(find "$root/companion" "$root/storefront" \
              \( -path '*/node_modules' -o -path '*/dist' -o -path '*/data' \) -prune \
              -o -name '*.js' -print0)

step "Storefront tests"
if [ -f "$root/storefront/package.json" ]; then
    ( cd "$root/storefront" && node --test 'test/**/*.test.js' ) || fail=1
else
    echo "skipped: storefront/package.json not found"
fi

step "Companion tests"
if [ -d "$root/companion/test" ]; then
    ( cd "$root/companion" && node --test 'test/**/*.test.js' ) || fail=1
else
    echo "skipped: companion/test not found"
fi

step "Python tests"
( cd "$root" && python3 -m unittest discover -s tests/python -t tests/python -v ) || fail=1

step "Docs build"
if python3 -c 'import markdown' 2>/dev/null; then
    date_override=""
    if [ -f "$root/docs/index.html" ]; then
        date_override="$(grep -o 'Updated [A-Z][a-z]* [0-9]\{4\}' "$root/docs/index.html" \
            | head -1 | sed 's/^Updated //')"
    fi
    ( cd "$root/docs_src" && PICO_DOCS_DATE="${date_override:-}" python3 build.py ) || fail=1
    if git -C "$root" rev-parse --git-dir >/dev/null 2>&1; then
        if ! git -C "$root" diff --exit-code -- docs >/dev/null; then
            echo "ERROR: docs/ is out of date; commit the regenerated files" >&2
            git -C "$root" --no-pager diff --stat -- docs >&2
            fail=1
        fi
    fi
else
    echo "skipped: python markdown module not installed (pip install markdown)"
fi

step "ShellCheck"
if [ "${SHELLCHECK_STRICT:-0}" = "1" ] && command -v shellcheck >/dev/null 2>&1; then
    ( cd "$root" && shellcheck -x \
        setup_env.sh launcher/c.sh launcher/recovery/c.sh \
        apps_sdk/build.sh wifi_module/build.sh scripts/*.sh ) || fail=1
else
    echo "skipped: set SHELLCHECK_STRICT=1 to run shellcheck (if installed)"
fi

if [ "$fail" -ne 0 ]; then
    echo
    echo "FAILED: some checks did not pass" >&2
    exit 1
fi
echo
echo "All host checks passed."
