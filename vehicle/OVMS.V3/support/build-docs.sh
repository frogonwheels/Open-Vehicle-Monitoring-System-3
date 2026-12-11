#!/usr/bin/env bash
# Build the OVMS documentation the way CI does, on Ubuntu/WSL.
#
# Creates (and reuses) a Python virtual environment, installs the docs
# requirements into it (Ubuntu blocks system-wide pip installs via PEP 668),
# and runs the Sphinx build. CI parity: warnings fail the build (-W).
#
# Usage:
#   bash vehicle/OVMS.V3/support/build-docs.sh            # CI-strict (-W)
#   bash vehicle/OVMS.V3/support/build-docs.sh --lenient  # warnings allowed
#
# Environment:
#   OVMS_DOCS_VENV   venv location
#                    (default: vehicle/OVMS.V3/tests/work/docs-venv, git-ignored)
#   OVMS_DOCS_OPTS   SPHINXOPTS override (default: -W, or empty with --lenient)
set -eu

usage() {
  cat <<'EOF'
Build the OVMS documentation like CI: Sphinx, warnings are errors.

Usage: build-docs.sh [--lenient] [-h|--help|-?]

Options:
  --lenient        allow Sphinx warnings (CI uses -W)
  -h, --help, -?   show this help

Environment:
  OVMS_DOCS_VENV   virtualenv location
                   (default tests/work/docs-venv, git-ignored)
  OVMS_DOCS_OPTS   SPHINXOPTS override (default -W; empty with --lenient)
EOF
}

case "${1:-}" in
  -h|--help|-\?) usage; exit 0 ;;
esac

ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
DOCS="$ROOT/docs"
VENV=${OVMS_DOCS_VENV:-"$ROOT/vehicle/OVMS.V3/tests/work/docs-venv"}
OPTS=${OVMS_DOCS_OPTS:--W}

if [ "${1:-}" = "--lenient" ]; then
  OPTS=""
fi

# CI also apt-installs graphviz; the docs do not currently render graphs,
# so a missing dot is only noted:
if ! command -v dot >/dev/null 2>&1; then
  echo "note: graphviz (dot) not found - CI installs it, the current docs do not use it"
fi

# One-time setup (re-run of pip is quick and keeps requirements fresh):
if [ ! -x "$VENV/bin/sphinx-build" ]; then
  echo "setting up documentation venv in $VENV"
  if ! python3 -m venv "$VENV"; then
    echo "error: venv creation failed - on Ubuntu: sudo apt install python3-venv" >&2
    exit 1
  fi
fi
"$VENV/bin/pip" install -q --upgrade -r "$DOCS/source/requirements.txt" sphinx sphinx_rtd_theme

echo "building documentation (SPHINXOPTS='$OPTS')"
make -C "$DOCS" SPHINXBUILD="$VENV/bin/sphinx-build" SPHINXOPTS="$OPTS" html

echo
echo "documentation built: $DOCS/build/html/index.html"
