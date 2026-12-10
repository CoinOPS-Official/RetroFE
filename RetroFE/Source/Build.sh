#!/usr/bin/env bash
set -euo pipefail
source_dir=$(cd -- "$(dirname -- "$0")" && pwd)
build_dir="$source_dir/../Build"
jobs=3
skip_update=()
configure_only=0
skip_tests=0
while (($#)); do
    case "$1" in
        --build-dir) build_dir=$2; shift 2 ;;
        --jobs) jobs=$2; shift 2 ;;
        --skip-openhi2txt-update) skip_update=(--skip-update); shift ;;
        --configure-only) configure_only=1; shift ;;
        --skip-tests) skip_tests=1; shift ;;
        --help) echo 'Build.sh [--build-dir DIR] [--jobs N] [--skip-openhi2txt-update] [--configure-only] [--skip-tests] [-- CMake options]'; exit 0 ;;
        --) shift; break ;;
        *) echo "Unknown build option: $1" >&2; exit 2 ;;
    esac
done
mkdir -p -- "$build_dir"
build_dir=$(cd -- "$build_dir" && pwd)
python3 "$source_dir/cmake/update_openhi2txt.py" --source-root "$source_dir/.." \
    --receipt "$build_dir/openhi2txt-selection.json" "${skip_update[@]}"
cmake -S "$source_dir" -B "$build_dir" -DCMAKE_BUILD_TYPE=Release \
    -DRETROFE_BUILD_TESTING=ON -DBUILD_TESTING=ON \
    "-DPython3_EXECUTABLE=$(command -v python3)" "$@"
if ((configure_only)); then exit 0; fi
cmake --build "$build_dir" --parallel "$jobs"
if ((!skip_tests)); then ctest --test-dir "$build_dir" --output-on-failure; fi
echo "Executable and runtime: $build_dir/bin"
