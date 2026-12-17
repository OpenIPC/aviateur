#!/bin/bash
set -e

GREEN='\033[0;32m'
RED='\033[0;31m'
NC='\033[0m'

VERSION="${VERSION:-}"
MACOS_DEPLOYMENT_TARGET="${MACOS_DEPLOYMENT_TARGET:-15.0}"

echo -e "${GREEN}Building Aviateur for macOS...${NC}"

rm -rf build-macos
mkdir -p build-macos
cd build-macos

INSTALL_DIR="$(pwd)/dist"

echo -e "${GREEN}Configuring CMake...${NC}"
cmake .. \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$INSTALL_DIR" \
    -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOS_DEPLOYMENT_TARGET" \
    -DCMAKE_OSX_ARCHITECTURES="arm64"

echo -e "${GREEN}Compiling...${NC}"
cmake --build . --config Release -j"$(sysctl -n hw.ncpu)"

echo -e "${GREEN}Installing to bundle...${NC}"
cmake --install .

APP_BUNDLE="$INSTALL_DIR/aviateur.app"

echo -e "${GREEN}Checking bundle structure...${NC}"
ls -la "$APP_BUNDLE/Contents/"
ls -la "$APP_BUNDLE/Contents/MacOS/"
ls -la "$APP_BUNDLE/Contents/Resources/"

echo -e "${GREEN}Fixing up bundle dependencies...${NC}"
if [ -x "$(command -v otool)" ] && [ -x "$(command -v install_name_tool)" ]; then
    EXECUTABLE="$APP_BUNDLE/Contents/MacOS/aviateur"
    FRAMEWORKS_DIR="$APP_BUNDLE/Contents/Frameworks"

    echo "Checking direct dependencies for: $EXECUTABLE"
    otool -L "$EXECUTABLE"

    echo -e "${GREEN}Bundling recursive dependencies into Frameworks...${NC}"
    mkdir -p "$FRAMEWORKS_DIR"

    python3 - "$EXECUTABLE" "$FRAMEWORKS_DIR" <<'PYEOF'
import os
import shutil
import subprocess
import sys
from collections import deque

executable = os.path.abspath(sys.argv[1])
frameworks_dir = os.path.abspath(sys.argv[2])

NON_SYSTEM_PREFIXES = ("/opt/homebrew/", "/usr/local/")

def run(cmd):
    return subprocess.check_output(cmd, text=True)

def get_deps(macho_path):
    out = run(["otool", "-L", macho_path])
    lines = out.splitlines()[1:]  # skip header line
    deps = []
    for line in lines:
        line = line.strip()
        if not line:
            continue
        dep = line.split(" (", 1)[0].strip()
        deps.append(dep)
    return deps

def get_rpaths(macho_path):
    out = run(["otool", "-l", macho_path])
    rpaths = []
    lines = out.splitlines()
    for i, line in enumerate(lines):
        if line.strip() == "cmd LC_RPATH":
            for j in range(i + 1, min(i + 6, len(lines))):
                s = lines[j].strip()
                if s.startswith("path "):
                    rpaths.append(s.split("path ", 1)[1].rsplit(" (offset", 1)[0].strip())
                    break
    return rpaths

def is_non_system(dep):
    if dep.startswith("/System/") or dep.startswith("/usr/lib/"):
        return False
    return dep.startswith(NON_SYSTEM_PREFIXES) or dep.startswith(("@loader_path/", "@rpath/", "@executable_path/"))

def resolve_dep(dep, orig_dir):
    if dep.startswith("@loader_path/"):
        cand = os.path.join(orig_dir, dep[len("@loader_path/"):])
        return cand if os.path.exists(cand) else None
    if dep.startswith("@rpath/"):
        name = dep[len("@rpath/"):]
        for base in (orig_dir, "/opt/homebrew/lib", "/usr/local/lib"):
            cand = os.path.join(base, name)
            if os.path.exists(cand):
                return cand
        return None
    if dep.startswith("@executable_path/"):
        return None
    return dep if os.path.exists(dep) else None

queue = deque([(executable, os.path.dirname(executable), True)])
processed = set()
copied = {}  # lib_name -> (bundled_path, orig_dir)

while queue:
    target, orig_dir, is_exe = queue.popleft()
    if target in processed:
        continue
    processed.add(target)

    deps = get_deps(target)
    if not is_exe and deps:
        # First entry of a dylib's otool -L is its own LC_ID_DYLIB
        deps = deps[1:]

    for dep in deps:
        if not is_non_system(dep):
            continue
        lib_name = os.path.basename(dep)
        new_ref = f"@rpath/{lib_name}"

        if lib_name not in copied:
            src_path = resolve_dep(dep, orig_dir)
            if not src_path:
                print(f"Warning: could not resolve dependency {dep} (from {target})", file=sys.stderr)
                continue
            real_src = os.path.realpath(src_path)
            dst_path = os.path.join(frameworks_dir, lib_name)
            print(f"Copying dependency: {src_path} -> {dst_path}")
            shutil.copy2(real_src, dst_path)
            os.chmod(dst_path, 0o755)
            subprocess.check_call(["install_name_tool", "-id", new_ref, dst_path])
            copied[lib_name] = (dst_path, os.path.dirname(real_src))
            queue.append((dst_path, os.path.dirname(real_src), False))

        if dep != new_ref:
            subprocess.check_call(["install_name_tool", "-change", dep, new_ref, target])

desired_rpath = "@executable_path/../Frameworks"
if desired_rpath not in get_rpaths(executable):
    print(f"Adding rpath {desired_rpath} to {executable}")
    subprocess.check_call(["install_name_tool", "-add_rpath", desired_rpath, executable])

# Verify no non-system absolute paths remain
remaining = []
for macho in [executable] + [info[0] for info in copied.values()]:
    deps = get_deps(macho)
    if macho != executable and deps:
        deps = deps[1:]
    for dep in deps:
        if dep.startswith(NON_SYSTEM_PREFIXES):
            remaining.append((macho, dep))

if remaining:
    for macho, dep in remaining:
        print(f"ERROR: Unbundled dependency in {macho}: {dep}", file=sys.stderr)
    sys.exit(1)

print(f"Successfully bundled {len(copied)} dylibs into {frameworks_dir}")
PYEOF
else
    echo -e "${RED}Warning: otool or install_name_tool not found, skipping dependency fixup${NC}"
fi

echo -e "${GREEN}Verifying final dependencies...${NC}"
otool -L "$EXECUTABLE"

echo -e "${GREEN}Re-signing app bundle (ad-hoc)...${NC}"
codesign --force --deep --sign - "$APP_BUNDLE"

echo -e "${GREEN}Creating DMG manually...${NC}"
DMG_DIR="$(pwd)/dmg-temp"
rm -rf "$DMG_DIR"
mkdir -p "$DMG_DIR"

cp -r "$APP_BUNDLE" "$DMG_DIR/"

ln -s /Applications "$DMG_DIR/Applications"

OUT_DIR="../dist"
mkdir -p "$OUT_DIR"
if [ -n "$VERSION" ]; then
    DMG_NAME="Aviateur-${VERSION}-macos-arm64.dmg"
else
    DMG_NAME="Aviateur-macos-arm64.dmg"
fi
DMG_FILE="${OUT_DIR}/${DMG_NAME}"
DMG_SIZE=$(du -sk "$DMG_DIR" | awk '{print $1}')
DMG_SIZE=$((DMG_SIZE + 20480))

echo -e "${GREEN}Creating DMG with size ${DMG_SIZE}KB...${NC}"
hdiutil create -volname "Aviateur" \
    -srcfolder "$DMG_DIR" \
    -ov \
    -format UDZO \
    -fs "HFS+" \
    -size "${DMG_SIZE}k" \
    "$DMG_FILE"

if [ -f "$DMG_FILE" ]; then
    echo -e "${GREEN}Done! DMG created at: $DMG_FILE${NC}"
else
    echo -e "${RED}Error: DMG file not created${NC}"
    exit 1
fi

rm -rf "$DMG_DIR"
