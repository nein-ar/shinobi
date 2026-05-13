#!/bin/sh

set -eu

selfdir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
runnerbin=$selfdir/runner/runner

exec "$runnerbin" "$@"
