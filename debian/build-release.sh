#!/usr/bin/env bash

set -euo pipefail

repo_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
output_dir="${1:-"$repo_dir/dist/linux-mint-22.3"}"
image="fritzmonitor-build:noble"
run_options=()

if command -v docker >/dev/null 2>&1; then
    container=docker
elif command -v podman >/dev/null 2>&1; then
    container=podman
    run_options+=(--userns=keep-id)
else
    echo "Docker or Podman is required to build the Mint 22.3-compatible release." >&2
    exit 1
fi

mkdir -p "$output_dir"

"$container" build \
    --file "$repo_dir/debian/release/Dockerfile" \
    --tag "$image" \
    "$repo_dir"

"$container" run --rm \
    "${run_options[@]}" \
    --user "$(id -u):$(id -g)" \
    --volume "$repo_dir:/src:ro" \
    --volume "$output_dir:/output" \
    --workdir /output \
    "$image" \
    bash -euc '
        cmake -S /src -B /output/build -G "Unix Makefiles" \
            -DCMAKE_BUILD_TYPE=Release \
            -DFRITZMONITOR_BUILD_QT_APP=ON \
            -DFRITZMONITOR_BUILD_DEB=ON
        cmake --build /output/build --parallel
        ctest --test-dir /output/build --output-on-failure
        cp /output/build/fritzmonitor_*.deb /output/
    '

echo "Release package and build output: $output_dir"
