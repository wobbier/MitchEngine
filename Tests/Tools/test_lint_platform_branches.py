"""Tools/LintPlatformBranches.py: platform chains name their platforms and end in #error (WEB-15)."""
from pathlib import Path
import importlib.util
import subprocess
import sys
import unittest


ENGINE = Path(__file__).resolve().parents[2]
SCRIPT = ENGINE / "Tools" / "LintPlatformBranches.py"
spec = importlib.util.spec_from_file_location("LintPlatformBranches", SCRIPT)
lint = importlib.util.module_from_spec(spec)
spec.loader.exec_module(lint)

ERROR = '#error "No branch for this platform"\n'


def problems(source):
    return lint.lint_source("x.cpp", source)


class LintPlatformBranchesTests(unittest.TestCase):
    def test_engine_files_are_clean(self):
        result = subprocess.run([sys.executable, str(SCRIPT)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout)

    def test_explicit_chain_ending_in_error_passes(self):
        source = ("#if USING( ME_PLATFORM_WINDOWS )\na();\n#elif USING( ME_PLATFORM_LINUX ) // comment\nb();\n"
                  "#else\n// why\n" + ERROR + "#endif\n")
        self.assertEqual(problems(source), [])

    def test_lone_platform_if_passes(self):
        self.assertEqual(problems("#if USING( ME_PLATFORM_LINUX )\na();\n#endif\n"), [])

    def test_else_meaning_a_platform_fails(self):
        found = problems("#if USING( ME_PLATFORM_WINDOWS )\na();\n#else\nb();\n#endif\n")
        self.assertEqual(len(found), 1)
        self.assertIn("x.cpp:3", found[0])

    def test_chain_without_else_fails(self):
        found = problems("#if USING( ME_PLATFORM_WINDOWS )\na();\n#elif USING( ME_PLATFORM_MACOS )\nb();\n#endif\n")
        self.assertEqual(len(found), 1)
        self.assertIn("no '#else'", found[0])

    def test_negated_platform_fails(self):
        found = problems("#if !USING( ME_PLATFORM_WINDOWS )\na();\n#endif\n")
        self.assertTrue(any("negates" in problem for problem in found))

    def test_raw_ifdef_fails(self):
        found = problems("#ifdef ME_PLATFORM_LINUX\na();\n#endif\n")
        self.assertTrue(any("USING" in problem for problem in found))

    def test_nested_chains_are_checked_on_their_own(self):
        source = ("#if defined( __x86_64__ )\n"
                  "#if USING( ME_PLATFORM_WINDOWS )\na();\n#else\nb();\n#endif\n"
                  "#else\nc();\n#endif\n")
        found = problems(source)
        self.assertEqual(len(found), 1)
        self.assertIn("x.cpp:4", found[0])

    def test_commented_out_directives_are_ignored(self):
        source = "/*\n#if USING( ME_PLATFORM_WINDOWS )\n#else\n#endif\n*/\n// #if !USING( ME_PLATFORM_LINUX )\n"
        self.assertEqual(problems(source), [])


if __name__ == "__main__":
    unittest.main()
