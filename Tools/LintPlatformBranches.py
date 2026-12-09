#!/usr/bin/env python3
"""Platform branches name their platforms and end in #error (WEB-15).

An `#else` that quietly means "Linux" (or "not Windows") is how a new platform (the browser build,
ME_PLATFORM_WEB) compiles code that was never written for it. In the files listed below, every
preprocessor chain that tests a platform flag must:

  - test platforms positively: no `!USING( ME_PLATFORM_* )`, no raw `#ifdef` / `defined()` of a
    platform flag (Docs/Architecture.md: always `USING()`);
  - when it has an `#elif` or an `#else`, end in an `#else` whose only content is an `#error`.

A lone `#if USING( ME_PLATFORM_X ) ... #endif` (code that exists only there) is fine.

Usage: LintPlatformBranches.py [files...]   (paths relative to the engine root; default: FILES)
Exits 1 listing every offending chain. Runs from any directory.
"""
import os
import re
import sys

ENGINE_ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

# The files held to the rule. Add a file once its branches are explicit.
FILES = [
    "Modules/Dementia/Source/Path.cpp",
    "Modules/Dementia/Source/Core/CrashHandler.cpp",
    "Modules/Dementia/Source/Core/StackTrace.cpp",
    "Modules/Dementia/Source/Jobs/BackgroundLane.cpp",
    "Modules/Dementia/Source/Jobs/JobSystem.cpp",
    "Modules/Dementia/Source/Profiling/ThreadName.cpp",
    "Modules/Dementia/Source/Profiling/ThreadCpuTime.h",
    "Modules/Dementia/Source/Utils/PlatformUtils.cpp",
    "Modules/Moonlight/Source/Renderer.cpp",
    "Source/Engine/ControlChannel.cpp",
    "Source/Engine/Engine.cpp",
    "Source/Engine/QuitSignals.cpp",
    "Source/Net/NetTransportFactory.cpp",
    "Source/Net/UdpTransport.cpp",
    "Source/Window/SDLWindow.cpp",
]

DIRECTIVE = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif|error)\b(.*)$")
PLATFORM = re.compile(r"\bME_PLATFORM_\w+")
NEGATED = re.compile(r"!\s*USING\s*\(\s*ME_PLATFORM_\w+\s*\)")
RAW = re.compile(r"\bdefined\s*\(?\s*ME_PLATFORM_\w+")


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text)
    return text.split("//", 1)[0]


def logical_lines(source):
    """(line number, text) with backslash continuations joined and comments blanked."""
    raw = source.split("\n")
    lines = []
    in_comment = False
    index = 0
    while index < len(raw):
        number = index + 1
        text = raw[index]
        while text.endswith("\\") and index + 1 < len(raw):
            index += 1
            text = text[:-1] + " " + raw[index]
        index += 1
        # Blank out block comments spanning lines, so a commented-out directive doesn't count.
        out = ""
        position = 0
        while position < len(text):
            if in_comment:
                end = text.find("*/", position)
                if end < 0:
                    position = len(text)
                else:
                    in_comment = False
                    position = end + 2
            else:
                start = text.find("/*", position)
                line_comment = text.find("//", position)
                if line_comment >= 0 and ( start < 0 or line_comment < start ):
                    out += text[position:line_comment]
                    position = len(text)
                elif start < 0:
                    out += text[position:]
                    position = len(text)
                else:
                    out += text[position:start] + " "
                    in_comment = True
                    position = start + 2
        lines.append((number, out))
    return lines


class Chain:
    def __init__(self, number, keyword, condition):
        self.start = number
        self.conditions = [(number, keyword, condition)]
        self.has_alternative = False
        self.else_line = None
        self.else_content = []   # (number, text) of the #else body at this chain's level
        self.in_else = False


def lint(path):
    with open(path, encoding="utf-8", errors="replace") as handle:
        return lint_source(path, handle.read())


def lint_source(path, source):
    """The problems in one file's text (path only names them)."""
    problems = []
    stack = []
    for number, text in logical_lines(source):
        match = DIRECTIVE.match(text)
        if not match:
            if stack and stack[-1].in_else and text.strip():
                stack[-1].else_content.append((number, text.strip()))
            continue
        keyword, rest = match.group(1), strip_comments(match.group(2)).strip()
        if keyword in ("if", "ifdef", "ifndef"):
            if stack and stack[-1].in_else:
                stack[-1].else_content.append((number, text.strip()))
            stack.append(Chain(number, keyword, rest))
        elif keyword == "elif":
            if stack:
                stack[-1].conditions.append((number, keyword, rest))
                stack[-1].has_alternative = True
        elif keyword == "else":
            if stack:
                stack[-1].has_alternative = True
                stack[-1].in_else = True
                stack[-1].else_line = number
        elif keyword == "error":
            if stack and stack[-1].in_else:
                stack[-1].else_content.append((number, "#error"))
        elif keyword == "endif":
            if not stack:
                problems.append(f"{path}:{number}: #endif without #if")
                continue
            chain = stack.pop()
            problems.extend(check(path, chain))
    for chain in stack:
        problems.append(f"{path}:{chain.start}: #if without #endif")
    return problems


def check(path, chain):
    problems = []
    platform = any(PLATFORM.search(condition) for _, _, condition in chain.conditions)
    if not platform:
        return problems
    for number, keyword, condition in chain.conditions:
        if keyword in ("ifdef", "ifndef") and PLATFORM.search(condition):
            problems.append(f"{path}:{number}: #{keyword} {condition}: use #if USING( ... )")
        if NEGATED.search(condition):
            problems.append(f"{path}:{number}: '{condition}' negates a platform: name the platforms the branch is for")
        if RAW.search(condition):
            problems.append(f"{path}:{number}: '{condition}' tests a platform flag with defined(): use USING( ... )")
    if chain.has_alternative:
        if chain.else_line is None:
            problems.append(f"{path}:{chain.start}: platform chain has no '#else' + '#error' at its end")
        elif [content for _, content in chain.else_content] != ["#error"]:
            problems.append(f"{path}:{chain.else_line}: the '#else' of the platform chain at line {chain.start} must hold only an '#error'"
                            " (an #else that means one platform hides the next one)")
    return problems


def main(argv):
    files = argv[1:] or FILES
    problems = []
    for relative in files:
        path = relative if os.path.isabs(relative) else os.path.join(ENGINE_ROOT, relative)
        if not os.path.isfile(path):
            problems.append(f"{relative}: missing")
            continue
        problems.extend(p.replace(ENGINE_ROOT + os.sep, "") for p in lint(path))
    if problems:
        print("Platform branch lint: chains that don't name their platforms (Tools/LintPlatformBranches.py):")
        for problem in problems:
            print("  " + problem)
        return 1
    print(f"Platform branch lint: {len(files)} files clean")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
