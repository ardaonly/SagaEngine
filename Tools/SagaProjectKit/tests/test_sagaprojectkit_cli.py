#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""Run all SagaProjectKit CLI tests in deterministic order."""

# Keep these fixtures separate from SagaScript's cli_suite when both are
# collected together. CTest also runs this file directly.
if __name__ == "__main__" and not __package__:
    import sys
    from pathlib import Path

    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from SagaProjectKit.tests.cli_suite.test_validation import TESTS as VALIDATION_TESTS
from SagaProjectKit.tests.cli_suite.test_source_truth import TESTS as SOURCE_TRUTH_TESTS
from SagaProjectKit.tests.cli_suite.test_client_readiness import TESTS as CLIENT_READINESS_TESTS
from SagaProjectKit.tests.cli_suite.test_evaluation_plans import TESTS as EVALUATION_PLAN_TESTS
from SagaProjectKit.tests.cli_suite.test_templates import TESTS as TEMPLATE_TESTS

TESTS = (*VALIDATION_TESTS, *SOURCE_TRUTH_TESTS, *CLIENT_READINESS_TESTS, *EVALUATION_PLAN_TESTS, *TEMPLATE_TESTS)

def run_all() -> None:
    for test in TESTS:
        test()
    print(f"{len(TESTS)} SagaProjectKit CLI tests passed")

if __name__ == "__main__":
    run_all()
