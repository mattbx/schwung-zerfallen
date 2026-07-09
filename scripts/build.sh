#!/usr/bin/env bash
# Build Zerfallen module for Schwung (ARM64)
#
# Automatically uses Docker for cross-compilation if needed.
# Set CROSS_PREFIX to skip Docker (e.g., for native ARM builds).
set -e

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(dirname "$SCRIPT_DIR")"
IMAGE_NAME="schwung-builder"

# Check if we need Docker
if [ -z "$CROSS_PREFIX" ] && [ ! -f "/.dockerenv" ]; then
    echo "=== Zerfallen Module Build (via Docker) ==="
    echo ""

    # Fetch dr_wav.h before entering Docker — the Ubuntu container doesn't
    # have curl, and this is a one-time download the host can cache.
    if [ ! -f "$REPO_ROOT/src/dsp/dr_wav.h" ]; then
        echo "Fetching dr_wav.h (single-header WAV decoder)..."
        curl -sSL -o "$REPO_ROOT/src/dsp/dr_wav.h" \
            https://raw.githubusercontent.com/mackron/dr_libs/master/dr_wav.h
    fi

    # Build Docker image if needed
    if ! docker image inspect "$IMAGE_NAME" &>/dev/null; then
        echo "Building Docker image (first time only)..."
        docker build -t "$IMAGE_NAME" -f "$SCRIPT_DIR/Dockerfile" "$REPO_ROOT"
        echo ""
    fi

    # Run build inside container
    echo "Running build..."
    docker run --rm \
        -v "$REPO_ROOT:/build" \
        -u "$(id -u):$(id -g)" \
        -w /build \
        "$IMAGE_NAME" \
        ./scripts/build.sh

    echo ""
    echo "=== Done ==="
    exit 0
fi

# === Actual build (runs in Docker or with cross-compiler) ===
CROSS_PREFIX="${CROSS_PREFIX:-aarch64-linux-gnu-}"

cd "$REPO_ROOT"

echo "=== Building Zerfallen Module ==="
echo "Cross prefix: $CROSS_PREFIX"

# Ensure dr_wav.h is present (would have been fetched pre-Docker above,
# but this guards native/CI builds too).
if [ ! -f "src/dsp/dr_wav.h" ]; then
    echo "ERROR: src/dsp/dr_wav.h missing. Fetch it before building." >&2
    exit 1
fi

# Create build directories
mkdir -p build
mkdir -p dist/zerfallen

# Compile DSP plugin (with aggressive optimizations for CM4)
echo "Compiling DSP plugin..."
${CROSS_PREFIX}gcc -Ofast -shared -fPIC \
    -march=armv8-a -mtune=cortex-a72 \
    -fomit-frame-pointer -fno-stack-protector \
    -DNDEBUG \
    src/dsp/zerfallen.c src/dsp/zerfallen_core.c \
    -o build/zerfallen.so \
    -Isrc/dsp \
    -lm

# Copy files to dist (use cat to avoid ExtFS deallocation issues with Docker)
echo "Packaging..."
cat src/module.json > dist/zerfallen/module.json
[ -f src/help.json ] && cat src/help.json > dist/zerfallen/help.json
cat build/zerfallen.so > dist/zerfallen/zerfallen.so
chmod +x dist/zerfallen/zerfallen.so

# Create tarball for release
cd dist
tar -czvf zerfallen-module.tar.gz zerfallen/
cd ..

echo ""
echo "=== Build Complete ==="
echo "Output: dist/zerfallen/"
echo "Tarball: dist/zerfallen-module.tar.gz"
echo ""
echo "To install on Move:"
echo "  ./scripts/install.sh"
