#!/bin/bash
# Payload Manager - Versioned Build Script

# 1. Extract version from include/pldmgr.h
VERSION=$(grep '#define MENU_VERSION' include/pldmgr.h | awk '{print $3}' | tr -d '"' | tr -d '\r')

if [ -z "$VERSION" ]; then
    echo "Error: Could not find MENU_VERSION in include/pldmgr.h"
    exit 1
fi

OUTPUT_ELF="pldmgr_v${VERSION}.elf"
IMAGE_NAME="ps5-payload-sdk-pldmgr"

echo "--- Building Payload Manager v$VERSION ---"

# 2. Build React Frontend (on Host)
echo "[1/3] Building React Frontend..."
make frontend-build > /dev/null 2>&1
if [ $? -ne 0 ]; then
    echo "      !!! Frontend build FAILED!"
    exit 1
fi
echo "      Frontend build successful."

# 2b. Apply the current Dockerfile even if an image with this tag already exists.
# Docker reuses unchanged layers, but an SDK revision change must rebuild the CRT.
echo "      Building/verifying Docker image $IMAGE_NAME..."
if ! docker build -t "$IMAGE_NAME" -f Dockerfile.sdk .; then
    echo "      !!! Docker image build FAILED!"
    exit 1
fi
echo "      Docker image ready."

# 3. Build native ELF via Docker
echo "[2/3] Building native ELF via Docker..."
docker run --rm -v "$(pwd)":/src -w /src $IMAGE_NAME make clean all > /dev/null 2>&1

if [ $? -ne 0 ]; then
    echo "      !!! ELF build FAILED!"
    exit 1
fi
echo "      ELF build successful."

# 4. Rename output
if [ -f "pldmgr.elf" ]; then
    mv pldmgr.elf "$OUTPUT_ELF"
    echo "[3/3] Created versioned binary: $OUTPUT_ELF"
    echo "--- Build Complete! ---"
else
    echo "      !!! pldmgr.elf not found after build!"
    exit 1
fi
