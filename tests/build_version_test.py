"""Version ordering and PS4 package bounds for Actions builds."""
import importlib.util
from pathlib import Path
import unittest

spec = importlib.util.spec_from_file_location(
    "build_version", Path(__file__).resolve().parents[1] / ".github/scripts/build-version.py"
)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
version = module.build_version


class BuildVersionTest(unittest.TestCase):
    def test_runs_increase(self):
        self.assertEqual(version(1, []), "1.23")
        self.assertEqual(version(2, []), "1.24")

    def test_existing_release_is_exceeded(self):
        self.assertEqual(version(1, ["v1.35", "v1.22"]), "1.36")

    def test_model_and_prerelease_tags_are_ignored(self):
        self.assertEqual(version(1, ["models-1.22", "v9.99-beta"]), "1.23")

    def test_minor_rolls_over(self):
        self.assertEqual(version(78, []), "2.00")
        self.assertEqual(version(1, ["v1.99"]), "2.00")

    def test_bounds(self):
        for run, tags in [(0, []), (9878, []), (1, ["v99.99"])]:
            with self.assertRaises(ValueError):
                version(run, tags)

    def test_test_build_suffix_and_clean_release(self):
        self.assertEqual(module.display_version("1.25", 3, False), "1.25-run3")
        self.assertEqual(module.display_version("1.25", 3, True), "1.25")


if __name__ == "__main__":
    unittest.main()
