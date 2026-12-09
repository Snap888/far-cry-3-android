#!/bin/sh
# Run a command in the host-dev container with the project mounted at /w.
# Configure AC_HOST_ROOT / AC_DEV_IMAGE in work/local.env (see tools/env.sh) when the
# Docker daemon sees this checkout at a different path.
cd "$(dirname "$0")/.."
. ./tools/env.sh
exec docker run --rm -u "$(id -u):$(id -g)" -v "$AC_HOST_ROOT:/w" -w /w ${DOCK_ARGS:-} "$AC_DEV_IMAGE" sh -c "$*"
