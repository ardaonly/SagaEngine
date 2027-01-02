#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Run the complete SagaScript CLI contract suite in deterministic order."""

from __future__ import annotations

from cli_suite import test_foldlight
from cli_suite.test_analysis import TESTS as ANALYSIS_TESTS
from cli_suite.test_projection import TESTS as PROJECTION_TESTS
from cli_suite.test_block_operations import TESTS as BLOCK_OPERATION_TESTS
from cli_suite.test_patch_workflow import TESTS as PATCH_WORKFLOW_TESTS
from cli_suite.test_worker_protocol import TESTS as WORKER_PROTOCOL_TESTS
from cli_suite.test_module_usage import TESTS as MODULE_USAGE_TESTS
from cli_suite.test_physics_package import TESTS as PHYSICS_PACKAGE_TESTS
from cli_suite.test_audio_package import TESTS as AUDIO_PACKAGE_TESTS
from cli_suite.test_microphone_package import TESTS as MICROPHONE_PACKAGE_TESTS
from cli_suite.test_camera_package import TESTS as CAMERA_PACKAGE_TESTS
from cli_suite.test_windows_package import TESTS as WINDOWS_PACKAGE_TESTS
from cli_suite.test_webcam_package import TESTS as WEBCAM_PACKAGE_TESTS
from cli_suite.test_graphics_package import TESTS as GRAPHICS_PACKAGE_TESTS
from cli_suite.test_save_package import TESTS as SAVE_PACKAGE_TESTS
from cli_suite.test_json_package import TESTS as JSON_PACKAGE_TESTS
from cli_suite.test_http_package import TESTS as HTTP_PACKAGE_TESTS
from cli_suite.test_animation_package import TESTS as ANIMATION_PACKAGE_TESTS
from cli_suite.test_subscene_package import TESTS as SUBSCENE_PACKAGE_TESTS
from cli_suite.test_clone_package import TESTS as CLONE_PACKAGE_TESTS
from cli_suite.test_time_package import TESTS as TIME_PACKAGE_TESTS
from cli_suite.test_math_package import TESTS as MATH_PACKAGE_TESTS
from cli_suite.test_tween_package import TESTS as TWEEN_PACKAGE_TESTS
from cli_suite.test_package_code import TESTS as PACKAGE_CODE_TESTS
from cli_suite.test_language_service import TESTS as LANGUAGE_SERVICE_TESTS
from cli_suite.test_block_library import TESTS as BLOCK_LIBRARY_TESTS
from cli_suite.test_block_notes import TESTS as BLOCK_NOTES_TESTS
from cli_suite.test_block_game import TESTS as BLOCK_GAME_TESTS
from cli_suite.test_block_everyday import TESTS as BLOCK_EVERYDAY_TESTS
from cli_suite.test_block_families import TESTS as BLOCK_FAMILY_TESTS
from cli_suite.test_block_values import TESTS as BLOCK_VALUE_TESTS

TESTS = (
    test_foldlight.test_foldlight_mixed_scenes,
    *WORKER_PROTOCOL_TESTS,
    *MODULE_USAGE_TESTS,
    *PHYSICS_PACKAGE_TESTS,
    *AUDIO_PACKAGE_TESTS,
    *MICROPHONE_PACKAGE_TESTS,
    *CAMERA_PACKAGE_TESTS,
    *WEBCAM_PACKAGE_TESTS,
    *WINDOWS_PACKAGE_TESTS,
    *GRAPHICS_PACKAGE_TESTS,
    *SAVE_PACKAGE_TESTS,
    *JSON_PACKAGE_TESTS,
    *HTTP_PACKAGE_TESTS,
    *ANIMATION_PACKAGE_TESTS,
    *SUBSCENE_PACKAGE_TESTS,
    *CLONE_PACKAGE_TESTS,
    *TIME_PACKAGE_TESTS,
    *MATH_PACKAGE_TESTS,
    *TWEEN_PACKAGE_TESTS,
    *PACKAGE_CODE_TESTS,
    *LANGUAGE_SERVICE_TESTS,
    *BLOCK_LIBRARY_TESTS,
    *BLOCK_NOTES_TESTS,
    *BLOCK_GAME_TESTS,
    *BLOCK_EVERYDAY_TESTS,
    *BLOCK_FAMILY_TESTS,
    *BLOCK_VALUE_TESTS,
    *ANALYSIS_TESTS,
    *PROJECTION_TESTS,
    *BLOCK_OPERATION_TESTS,
    *PATCH_WORKFLOW_TESTS,
)


def main() -> None:
    for test in TESTS:
        test()
    print(f"{len(TESTS)} SagaScript CLI tests passed")


if __name__ == "__main__":
    main()
