#!/bin/bash
# iOS Build Script for Gambler
# This script configures and builds the iOS targets (Standalone and AUv3)

set -e  # Exit on error

# Colors for output
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

# Configuration
BUILD_DIR="build-ios"
CMAKE_EXECUTABLE="${CMAKE:-$(command -v cmake || echo /Applications/CLion.app/Contents/bin/cmake/mac/aarch64/bin/cmake)}"

# Parse command line arguments
BUILD_TYPE="Debug"
DEVICE_TYPE="device"  # simulator or device
CLEAN_BUILD=false
DEVICE_FAMILY="2"     # iPad only; -p adds iPhone for local testing
INSTALL=false         # -i: install + launch on a connected device (no Xcode window)
INSTALL_DEVICE=""     # --on: which one (a name/model/id substring), when several are around
OPEN_XCODE=true

print_usage() {
    echo "Usage: $0 [OPTIONS]"
    echo ""
    echo "Options:"
    echo "  -r, --release          Build in Release mode (default: Debug)"
    echo "  -d, --device           Build for device (default)"
    echo "  -s, --simulator        Build for the iOS Simulator"
    echo "  -c, --clean            Clean build directory before building"
    echo "  -p, --iphone           Also allow iPhone (local testing; release builds stay iPad-only)"
    echo "  -i, --install          Install and launch on a connected iPad/iPhone (implies --device, no Xcode)"
    echo "      --on NAME          Which device for --install: a name/model/id substring (e.g. mini)"
    echo "      --no-open          Don't open Xcode at the end"
    echo "  -h, --help             Show this help message"
    echo ""
    echo "Examples:"
    echo "  $0                     # Build Debug for device"
    echo "  $0 -r -d               # Build Release for device"
    echo "  $0 -c -s               # Clean build Debug for simulator"
    echo "  $0 -i                  # Build Debug, install and launch on the connected iPad"
    echo "  $0 -p -i --on iPhone      # iPhone + iPad build, onto the iPhone"
}

# Parse arguments
while [[ $# -gt 0 ]]; do
    case $1 in
        -r|--release)
            BUILD_TYPE="Release"
            shift
            ;;
        -d|--device)
            DEVICE_TYPE="device"
            shift
            ;;
        -s|--simulator)
            DEVICE_TYPE="simulator"
            shift
            ;;
        -c|--clean)
            CLEAN_BUILD=true
            shift
            ;;
        -p|--iphone)
            DEVICE_FAMILY="1,2"
            shift
            ;;
        -i|--install)
            INSTALL=true
            DEVICE_TYPE="device"
            OPEN_XCODE=false
            shift
            ;;
        --on)
            INSTALL_DEVICE="${2:?--on needs a device name}"
            shift 2
            ;;
        --no-open)
            OPEN_XCODE=false
            shift
            ;;
        -h|--help)
            print_usage
            exit 0
            ;;
        *)
            echo -e "${RED}Unknown option: $1${NC}"
            print_usage
            exit 1
            ;;
    esac
done

echo -e "${GREEN}=== Gambler iOS Build ===${NC}"
echo "Build Type: $BUILD_TYPE"
echo "Device Type: $DEVICE_TYPE"
echo "Device Family: $DEVICE_FAMILY (1 = iPhone, 2 = iPad)"
echo ""

# Which device to install on: physical iOS devices from devicectl (it lists simulators too),
# picked before building so a missing one fails fast
if [ "$INSTALL" = true ]; then
    [ "$DEVICE_TYPE" = "device" ] || { echo -e "${RED}--install is for devices, not the simulator${NC}"; exit 1; }
    devices_json=$(mktemp)
    xcrun devicectl list devices --json-output "$devices_json" >/dev/null 2>&1 \
        || { echo -e "${RED}devicectl failed (needs Xcode 15+)${NC}"; exit 1; }
    DEVICES=$(python3 - "$devices_json" <<'EOF2'
import json, sys
for d in json.load(open(sys.argv[1]))["result"]["devices"]:
    hw, cp, dp = d.get("hardwareProperties", {}), d.get("connectionProperties", {}), d.get("deviceProperties", {})
    if hw.get("platform") == "iOS" and hw.get("reality") == "physical" and cp.get("tunnelState") != "unavailable":
        print("\t".join([d["identifier"], dp.get("name", ""), hw.get("marketingName", ""), cp.get("tunnelState", "")]))
EOF2
)
    rm -f "$devices_json"
    MATCH=$(printf '%s\n' "$DEVICES" | grep -i -- "${INSTALL_DEVICE:-.}" || true)
    CONNECTED=$(printf '%s\n' "$MATCH" | grep -w "connected" || true)
    [ -n "$CONNECTED" ] && MATCH="$CONNECTED"
    if [ -z "$MATCH" ]; then
        echo -e "${RED}No device found${INSTALL_DEVICE:+ matching '$INSTALL_DEVICE'}.${NC} Unlock it, connect it (cable the first time),"
        echo "trust this Mac and turn on Settings > Privacy & Security > Developer Mode. Paired devices:"
        printf '%s\n' "$DEVICES" | column -t -s $'\t'
        exit 1
    fi
    if [ "$(printf '%s\n' "$MATCH" | wc -l)" -gt 1 ]; then
        echo -e "${RED}Several devices match; pick one with --on:${NC}"
        printf '%s\n' "$MATCH" | column -t -s $'\t'
        exit 1
    fi
    DEVICE_ID=$(printf '%s' "$MATCH" | cut -f1)
    DEVICE_NAME=$(printf '%s' "$MATCH" | cut -f2)
    echo "Install on: $DEVICE_NAME"
    echo ""
fi

# Clean if requested
if [ "$CLEAN_BUILD" = true ]; then
    echo -e "${YELLOW}Cleaning build directory...${NC}"
    rm -rf "$BUILD_DIR"
fi

# Create build directory
mkdir -p "$BUILD_DIR"

# Set SDK based on device type
if [ "$DEVICE_TYPE" = "simulator" ]; then
    SDK="iphonesimulator"
    DESTINATION="generic/platform=iOS Simulator"
else
    SDK="iphoneos"
    DESTINATION="generic/platform=iOS"
fi

echo -e "${GREEN}Step 1: Configuring CMake for iOS...${NC}"
"$CMAKE_EXECUTABLE" -B"$BUILD_DIR" -GXcode \
    -DCMAKE_SYSTEM_NAME=iOS \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 \
    -DCMAKE_OSX_SYSROOT=$SDK \
    -DGAMBLER_DEVICE_FAMILY="$DEVICE_FAMILY" \
    -DCMAKE_BUILD_TYPE="$BUILD_TYPE"

echo ""
echo -e "${GREEN}Step 2: Building Standalone app...${NC}"
"$CMAKE_EXECUTABLE" --build "$BUILD_DIR" \
    --config "$BUILD_TYPE" \
    --target Gambler2_Standalone \
    -- -sdk $SDK -destination "$DESTINATION" -allowProvisioningUpdates

echo ""
echo -e "${GREEN}Step 3: Building AUv3 plugin...${NC}"
"$CMAKE_EXECUTABLE" --build "$BUILD_DIR" \
    --config "$BUILD_TYPE" \
    --target Gambler2_AUv3 \
    -- -sdk $SDK -destination "$DESTINATION" -allowProvisioningUpdates

echo ""
echo -e "${GREEN}=== Build Complete! ===${NC}"
echo ""
echo "Build artifacts location:"
echo "  $BUILD_DIR/Gambler2_artefacts/$BUILD_TYPE/"
echo ""
echo "To open in Xcode:"
echo "  open $BUILD_DIR/Gambler2.xcodeproj"
echo ""
echo "To archive for App Store (device builds only):"
echo "  1. Open the Xcode project"
echo "  2. Select 'Any iOS Device' as the destination"
echo "  3. Product -> Archive"
echo "  4. Use the Organizer to distribute"

if [ "$INSTALL" = true ]; then
    APP="$BUILD_DIR/Gambler2_artefacts/$BUILD_TYPE/Standalone/Gambler.app"
    [ -d "$APP" ] || APP=$(find "$BUILD_DIR/Gambler2_artefacts/$BUILD_TYPE/Standalone" -maxdepth 1 -name "*.app" | head -1)
    [ -d "$APP" ] || { echo -e "${RED}Built app not found in $BUILD_DIR/Gambler2_artefacts/$BUILD_TYPE/Standalone${NC}"; exit 1; }
    BUNDLE_ID=$(/usr/libexec/PlistBuddy -c "Print :CFBundleIdentifier" "$APP/Info.plist")
    echo ""
    echo -e "${GREEN}Step 4: Installing on $DEVICE_NAME...${NC}"
    echo "  $APP ($BUNDLE_ID), built $(stat -f '%Sm' "$APP/$(/usr/libexec/PlistBuddy -c 'Print :CFBundleExecutable' "$APP/Info.plist")")"
    xcrun devicectl device install app --device "$DEVICE_ID" "$APP" \
        || { echo -e "${RED}Install failed: is the device unlocked?${NC}"; exit 1; }
    echo -e "${GREEN}Step 5: Launching...${NC}"
    xcrun devicectl device process launch --terminate-existing --device "$DEVICE_ID" "$BUNDLE_ID" \
        || echo -e "${YELLOW}Installed, but launching failed: unlock the device. If it says the developer isn't trusted:
  Settings > General > VPN & Device Management > your Apple ID > Trust.${NC}"
    echo "The AUv3 shows up in hosts (AUM, Drambo, GarageBand) once the app has been launched."
fi

if [ "$OPEN_XCODE" = true ]; then
    open ${BUILD_DIR}/Gambler2.xcodeproj
fi
