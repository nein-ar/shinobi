#!/bin/sh

set -e

cd -- "$(dirname -- "$0")"
make_path=$(pwd)/shin-make
exec perl ./run_make_tests.pl -make "$make_path" "$@"
