#!/usr/bin/env python3
"""Checks what a native run of a web cook read (the "Web cook, Lean Player" step of RunChecks.sh).

A desktop OpenGL context loads GLSL shader binaries (.glsl.bin), but a web cook ships GLSL ES 3.00
ones (.essl.bin) for WebGL2. So the native run mounts the web cook's pak and, beside it, a folder
holding only the GLSL twins of the shipped stages. This script reads the run's --record-deps file
and the cook's CookManifest.json and fails unless:

  - every read came from the web cook, except GLSL shader binaries;
  - every GLSL shader binary the run read has its .essl.bin in the cook (so the browser build would
    find every stage this run loaded).

  Engine/Tools/CheckWebCookReads.py --cook .tmp/WebCook/StaticScene/cook --reads .tmp/WebCook/StaticScene/reads.json
"""
import argparse
import json
import sys

# Written by the cooker beside the content; the pak carries them though the manifest doesn't list them.
COOK_INDEX = {"AssetRegistry.json", "CookManifest.json"}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cook", required=True, help="the web cook's tree (holds CookManifest.json)")
    parser.add_argument("--reads", required=True, help="the run's --record-deps file")
    args = parser.parse_args()

    with open(f"{args.cook}/CookManifest.json") as file:
        manifest = json.load(file)
    with open(args.reads) as file:
        reads = json.load(file)["Reads"]
    if manifest.get("Platform") != "web":
        print(f"FAIL  {args.cook} is a {manifest.get('Platform')} cook, not a web one")
        return 1
    shipped = {entry["Path"] for entry in manifest["Files"]} | COOK_INDEX

    gl_binaries = 0
    problems = []
    for read in reads:
        if read.endswith(".glsl.bin"):
            gl_binaries += 1
            web_binary = read[: -len(".glsl.bin")] + ".essl.bin"
            if web_binary not in shipped:
                problems.append(f"{read} was loaded but the web cook has no {web_binary}")
        elif read not in shipped:
            problems.append(f"{read} was read but isn't in the web cook")
    for problem in problems:
        print(f"FAIL  {problem}")
    if gl_binaries == 0 or gl_binaries == len(reads):
        print(f"FAIL  {args.reads} recorded {len(reads)} reads, {gl_binaries} of them GLSL binaries: not a run that drew the cook's content")
        return 1
    if problems:
        return 1
    print(f"ok    {len(reads)} reads: {len(reads) - gl_binaries} from the web cook, {gl_binaries} GLSL stand-ins, each with its shipped .essl.bin")
    return 0


if __name__ == "__main__":
    sys.exit(main())
