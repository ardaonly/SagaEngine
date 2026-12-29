# SPDX-License-Identifier: MPL-2.0
"""Keep the root VERSION file the single source of the engine version.

These checks fail when a second place starts carrying its own version, or
when the release path (CHANGELOG, release workflow) drifts from VERSION.
"""

from __future__ import annotations

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[4]
SEMVER = re.compile(r"^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$")


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


class VersionSourceTests(unittest.TestCase):
    def test_version_file_is_plain_semver(self) -> None:
        raw = read("VERSION")
        self.assertRegex(raw.strip(), SEMVER)
        self.assertEqual(raw.strip().count("\n"), 0, "VERSION must be one line")

    def test_cmake_project_version_comes_from_version_file(self) -> None:
        cmake = read("CMakeLists.txt")
        self.assertIn('file(READ "${CMAKE_SOURCE_DIR}/VERSION" SAGA_PROJECT_VERSION)', cmake)
        self.assertIn("project(SagaEngine VERSION ${SAGA_PROJECT_VERSION}", cmake)

    def test_conan_version_comes_from_version_file(self) -> None:
        conanfile = read("conanfile.py")
        self.assertIn('with_name("VERSION")', conanfile)
        self.assertIn("version = _read_root_version()", conanfile)

    def test_version_is_not_a_global_compile_definition(self) -> None:
        # A version or commit on every target's command line rebuilds the
        # whole engine on each commit; code includes SagaEngine/BuildVersion.h.
        flags = read("cmake/modules/SagaCompilerFlags.cmake")
        for macro in ("SAGA_VERSION=", "SAGA_COMMIT=", "BUILD_TIMESTAMP="):
            self.assertNotIn(macro, flags)

    def test_distribution_metadata_uses_build_version(self) -> None:
        template = read("cmake/templates/saga_version.json.in")
        self.assertIn('"buildVersion": "@SAGA_VERSION_STRING@"', template)
        self.assertIn('"distributionVersion": "@SAGA_DISTRIBUTION_VERSION@"', template)
        header = read("cmake/templates/SagaBuildVersion.h.in")
        self.assertIn('#define SAGA_VERSION_STRING "@SAGA_VERSION_STRING@"', header)


class ReleasePathTests(unittest.TestCase):
    def test_changelog_has_unreleased_and_valid_release_headings(self) -> None:
        changelog = read("CHANGELOG.md")
        self.assertIn("\n## [Unreleased]\n", changelog)
        version = read("VERSION").strip()
        for heading in re.findall(r"^## \[([^\]]+)\](.*)$", changelog, re.MULTILINE):
            name, rest = heading
            if name == "Unreleased":
                continue
            self.assertRegex(name, SEMVER, f"bad changelog version: {name}")
            self.assertRegex(rest, r"^ - \d{4}-\d{2}-\d{2}$", f"{name} needs ' - YYYY-MM-DD'")
            # A released heading may not be newer than VERSION: VERSION
            # always names the release in progress or the one just tagged.
            as_tuple = tuple(int(part) for part in name.split("."))
            self.assertLessEqual(as_tuple, tuple(int(p) for p in version.split(".")))

    def test_release_workflow_rejects_tag_that_does_not_match_version(self) -> None:
        workflow = read(".github/workflows/release.yml")
        self.assertIn('tags:\n      - "v*"', workflow)
        self.assertIn('version="$(tr -d \'[:space:]\' < VERSION)"', workflow)
        self.assertIn('if [ "$tag" != "v$version" ]; then', workflow)
        self.assertIn("CHANGELOG.md has no", workflow)
        self.assertIn("--version", workflow)

    def test_preview_channel_controls_github_release_status(self) -> None:
        workflow = read(".github/workflows/release.yml")
        publish = workflow.split("  publish:\n", 1)[1]
        self.assertIn("Config/ReleaseChannel.txt", publish)
        self.assertIn('if [[ "$channel" != Stable ]]; then', publish)
        self.assertIn("flags+=(--prerelease)", publish)
        self.assertIn('--title "$title" "${flags[@]}"', publish)
        self.assertIn("--verify-tag", publish)

    def test_release_guide_exists(self) -> None:
        guide = read("SagaWiki/library/engine/releasing.md")
        self.assertIn("git tag v", guide)
        self.assertIn("VERSION", guide)


if __name__ == "__main__":
    unittest.main()
