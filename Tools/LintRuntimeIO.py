#!/usr/bin/env python3
"""Bans raw read-side file I/O (std::ifstream, std::fstream, fopen) in runtime code.

Runtime reads go through the VFS (Engine/Docs/VFS.md), so overlays, user:// and later pak
mounts apply everywhere. Writers (std::ofstream) and the allowlisted files below stay raw.
Runs from any working directory (a game root with the engine in Engine/, or an engine
checkout's own root): it finds the engine from its own location. Exits 1 listing any new
offender, and also when it found no files to check.
"""
import os
import re
import sys

# The engine root: this script lives in its Tools/ folder.
ENGINE_ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

# Relative to the engine root.
SCAN_DIRS = [
    "Source",
    "Modules/Moonlight/Source",
    "Modules/Dementia/Source",
]

# Engine-relative file -> why raw I/O is allowed there. Keep reasons honest; new entries need one.
ALLOWED = {
    "Modules/Dementia/Source/VFS/VFS.h": "the VFS itself (VfsFileStream backend)",
    "Modules/Dementia/Source/VFS/VFS.cpp": "the VFS itself (physical backend)",
    "Modules/Dementia/Source/VFS/DirectoryMount.cpp": "the VFS itself (physical backend)",
    "Modules/Dementia/Source/VFS/Pak.cpp": "the VFS itself (.mpak writer/reader)",
    "Source/Terrain/TerrainStreamArchive.cpp": "random-access streaming archive; moves behind the VFS stream source with VFS-3",
    "Modules/Moonlight/Source/Graphics/TerrainTextureCache.cpp": "chunked fingerprints over huge sources + derived cache; VFS-3 stream source",
    "Source/Terrain/TerrainRecovery.cpp": "editor recovery journal (derived state, write/read-back)",
    "Source/Terrain/TerrainFileOperations.cpp": "editor terrain document I/O",
    "Modules/Moonlight/Source/Graphics/ShaderDependencies.cpp": "compiler depfiles (derived build artifacts, editor hot reload)",
    "Modules/Dementia/Source/Utils/PlatformUtils.cpp": "platform glue, not game content",
    "Modules/Dementia/Source/Resource/AssetDatabase.cpp": "editor/tools asset database caches",
    "Modules/Dementia/Source/Core/StackTrace.cpp": "crash diagnostics",
    "Source/Tools/Build/BuildGame.cpp": "Build Game reads build-machine files (the solution makefile, the build's own runtimeconfig), not game content",
    "Source/Tools/Projects/ProjectLibrary.cpp": "the Project Hub reads other projects, templates and the per-user recent list, outside the open project's mounts",
    "Source/Mods/Mods.cpp": "MOD-1 reads each mod folder's mod.json to decide what to mount, before the mod's mount exists",
    "Modules/Dementia/Source/Core/CrashHandler.cpp": "crash diagnostics: the crash directory's acknowledgement marker, outside any mount",
    "Source/Tools/Cook/Cooker.cpp": "the cooker ships a platform-specific cook of a file (a web texture twin) from its own build output, outside any mount",
    "Source/Engine/NetLaunch.cpp": "ReadGitCommit reads the checkout's .git (HEAD, refs, packed-refs) to stamp the build's commit, outside any mount",
    "Modules/Dementia/Source/Jobs/JobSystem.cpp": "Linux physical core count reads /sys/devices/system/cpu topology: host hardware files, outside any mount",
}

TOKEN = re.compile(r"std::ifstream|std::fstream|\bfopen\s*\(")


def main():
    offenders = []
    checked = 0
    for scan in SCAN_DIRS:
        for root, _, files in os.walk(os.path.join(ENGINE_ROOT, scan)):
            for name in files:
                if not name.endswith((".cpp", ".h", ".hpp")):
                    continue
                full = os.path.join(root, name)
                path = os.path.relpath(full, ENGINE_ROOT).replace(os.sep, "/")
                checked += 1
                if path in ALLOWED:
                    continue
                with open(full, encoding="utf-8", errors="replace") as handle:
                    for number, line in enumerate(handle, 1):
                        stripped = line.lstrip()
                        if stripped.startswith("//"):
                            continue
                        if TOKEN.search(line):
                            offenders.append(f"{path}:{number}: {stripped.rstrip()}")
    if checked == 0:
        print(f"Runtime I/O lint: found no source files under {ENGINE_ROOT} ({', '.join(SCAN_DIRS)}); nothing was checked.")
        return 1
    if offenders:
        print(f"Raw read-side file I/O in runtime code ({checked} files checked; route it through the VFS, or")
        print("allowlist it with a reason in Tools/LintRuntimeIO.py; paths are relative to the engine root):")
        for offender in offenders:
            print("  " + offender)
        return 1
    print(f"Runtime I/O lint: clean ({checked} files checked, {len(ALLOWED)} allowlisted).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
