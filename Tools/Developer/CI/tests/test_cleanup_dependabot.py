# SPDX-License-Identifier: MPL-2.0

from __future__ import annotations

import copy
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import cleanup_dependabot as cleaner  # noqa: E402


class DependabotCleanupTests(unittest.TestCase):
    def setUp(self) -> None:
        self.sha = "a" * 40
        self.name = "dependabot/github_actions/actions/example-2"
        repo = {"full_name": cleaner.REPO}
        self.branch = {"name": self.name, "protected": False, "commit": {"sha": self.sha}}
        self.pr = {
            "number": 13, "state": "closed", "closed_at": "2026-12-21T10:00:00Z",
            "user": {"login": cleaner.BOT, "type": "Bot"},
            "base": {"repo": repo, "ref": "main"},
            "head": {"repo": repo, "ref": self.name, "sha": self.sha},
        }
        self.commits = [{"sha": self.sha, "author": {"login": cleaner.BOT},
                         "commit": {"verification": {"verified": True}}}]
        self.open = []
        self.history = [self.pr]
        api = patch.object(cleaner, "pages", side_effect=self.pages)
        api.start()
        self.addCleanup(api.stop)
        push = patch.object(cleaner.subprocess, "run")
        self.push = push.start()
        self.addCleanup(push.stop)

    def pages(self, resource, **params):
        if resource == "branches":
            return [self.branch]
        if resource == "pulls" and params == {"state": "open"}:
            return self.open
        if resource == "pulls" and params == {"state": "all", "head": "ardaonly:" + self.name}:
            return self.history
        if resource == "pulls/13/commits":
            return self.commits
        self.fail((resource, params))

    def test_preview_then_delete_only_the_reviewed_ref(self) -> None:
        cleaner.cleanup(False)
        self.push.assert_not_called()
        cleaner.cleanup(True)
        ref = "refs/heads/" + self.name
        self.push.assert_called_once_with([
            "git", "push", "--no-follow-tags", f"--force-with-lease={ref}:{self.sha}",
            "origin", ":" + ref], check=True)

    def test_does_not_touch_protected_changed_or_unrelated_branches(self) -> None:
        for changes in ({"protected": True}, {"commit": {"sha": "b" * 40}},
                        {"name": "main"}, {"name": "feature/dependabot/test"}):
            with self.subTest(changes=changes):
                self.assertFalse(cleaner.eligible({**self.branch, **changes}))

    def test_no_matching_pr_or_ambiguous_history(self) -> None:
        for self.history in ([], [self.pr, self.pr]):
            self.assertFalse(cleaner.eligible(self.branch))

    def test_open_reopened_fork_or_human_pr_is_kept(self) -> None:
        for field, value in (("state", "open"), ("closed_at", None),
                             ("user", {"login": "developer", "type": "User"}),
                             ("head", {**self.pr["head"], "repo": {"full_name": "fork/SagaEngine"}})):
            with self.subTest(field=field):
                self.history = [{**self.pr, field: value}]
                self.assertFalse(cleaner.eligible(self.branch))
        self.history = [self.pr]
        for side in ("base", "head"):
            other = copy.deepcopy(self.pr)
            other[side]["ref"] = self.name
            other["base" if side == "head" else "head"]["ref"] = "other"
            self.open = [other]
            self.assertFalse(cleaner.eligible(self.branch))

    def test_preserves_contributor_work_and_unsigned_commits(self) -> None:
        extra = copy.deepcopy(self.commits[0])
        extra["author"]["login"] = "developer"
        self.commits.insert(0, extra)
        self.assertFalse(cleaner.eligible(self.branch))
        self.commits.pop(0)
        self.commits[0]["commit"]["verification"]["verified"] = False
        self.assertFalse(cleaner.eligible(self.branch))

    def test_changed_remote_is_never_retried_without_a_lease(self) -> None:
        self.push.side_effect = subprocess.CalledProcessError(1, ["git", "push"])
        with self.assertRaises(subprocess.CalledProcessError):
            cleaner.cleanup(True)
        self.assertEqual(self.push.call_count, 1)


if __name__ == "__main__":
    unittest.main()
