# SPDX-License-Identifier: MPL-2.0

"""Remove only the unchanged, bot-owned heads of closed Dependabot PRs."""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
from urllib.parse import urlencode

REPO = "ardaonly/SagaEngine"
BOT = "dependabot[bot]"


def pages(resource: str, **params: str) -> list[dict]:
    query = urlencode({"per_page": "100", **params})
    result = subprocess.check_output([
        "gh", "api", "--paginate", "--slurp", f"repos/{REPO}/{resource}?{query}",
    ])
    return [row for page in json.loads(result) for row in page]


def eligible(branch: dict) -> bool:
    name = branch["name"]
    sha = branch["commit"]["sha"]
    if (branch.get("protected") is not False or not name.startswith("dependabot/")
            or not re.fullmatch(r"[0-9a-f]{40}", sha)):
        return False

    # A branch name can be reused. Match the closed PR to this exact revision.
    owner = REPO.split("/")[0]
    pulls = pages("pulls", state="all", head=f"{owner}:{name}")
    matches = [pr for pr in pulls if pr["head"]["sha"] == sha]
    if len(matches) != 1:
        return False
    pr = matches[0]
    if (pr["state"] != "closed" or not pr["closed_at"]
            or pr["user"]["login"] != BOT or pr["user"]["type"] != "Bot"
            or pr["base"]["ref"] != "main" or pr["base"]["repo"]["full_name"] != REPO
            or pr["head"]["ref"] != name or (pr["head"]["repo"] or {}).get("full_name") != REPO):
        return False

    # A maintainer may have added work to a bot PR before it was closed.
    commits = pages(f"pulls/{pr['number']}/commits")
    if not commits or commits[-1]["sha"] != sha:
        return False
    for item in commits:
        if ((item["author"] or {}).get("login") != BOT
                or item["commit"]["verification"].get("verified") is not True):
            return False

    # Check both sides immediately before deletion, including PRs targeting this branch.
    return not any(p["head"]["ref"] == name or p["base"]["ref"] == name
                   for p in pages("pulls", state="open"))


def cleanup(apply: bool) -> None:
    for branch in pages("branches"):
        name = branch["name"]
        if not name.startswith("dependabot/"):
            continue
        if not eligible(branch):
            print(f"Keep {name}")
            continue
        if not apply:
            print(f"Would delete {name}")
            continue
        # The remote must still point to the reviewed commit when Git deletes it.
        ref = f"refs/heads/{name}"
        sha = branch["commit"]["sha"]
        subprocess.run(["git", "push", "--no-follow-tags", f"--force-with-lease={ref}:{sha}",
                        "origin", f":{ref}"], check=True)
        print(f"Deleted {name}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--apply", action="store_true", help="Delete eligible branches")
    args = parser.parse_args()
    if args.apply and (os.environ.get("GITHUB_REPOSITORY") != REPO
                       or os.environ.get("GITHUB_REF") != "refs/heads/main"
                       or os.environ.get("GITHUB_EVENT_NAME") not in ("schedule", "push", "workflow_dispatch")):
        parser.error("--apply requires a trusted main workflow")
    cleanup(args.apply)
