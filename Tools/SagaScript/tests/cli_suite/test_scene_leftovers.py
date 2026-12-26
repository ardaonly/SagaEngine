# SPDX-License-Identifier: MPL-2.0
"""A scene keeps working when its script stops using something the scene still lists."""
from __future__ import annotations

from .support.environment import *
from .support.worker import *


def test_a_capability_the_script_stopped_using_is_dropped_with_a_warning() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project)
        scene_path = project / "Scenes" / "StarterArena.sagascene"
        scene = json.loads(scene_path.read_text(encoding="utf-8"))
        attachment = next(component for entity in scene["entities"] for component in entity["components"]
                          if component["type"] == "BehaviorAttachment")
        # The door once also left the game; its script no longer does.
        attachment["requiredCapabilities"].append("Runtime.Exit")
        scene_path.write_text(json.dumps(scene, indent=2) + "\n", encoding="utf-8")

        scripts = root / "scripts"
        request, result, progress, _ = prepare_worker_request(root / "worker", project, scripts, "leftovers")
        worker = run_cli("worker", "--request", str(request), "--result", str(result), "--progress", str(progress))
        assert worker.returncode == 0, worker.stderr + worker.stdout

        content = root / "content"
        env = dict(os.environ, DOTNET_SYSTEM_GLOBALIZATION_INVARIANT="1")
        compiled = subprocess.run(
            ["dotnet", str(PACKAGER_ASSEMBLY), "compile-content", "--project", str(project / "StarterArena.sagaproj"),
             "--script-manifest", str(scripts / "manifests" / "current.json"), "--out", str(content)],
            cwd=REPO_ROOT, env=env, text=True, capture_output=True, check=False)
        assert compiled.returncode == 0, compiled.stderr + compiled.stdout
        diagnostics = json.loads((content / "compile-result.json").read_text(encoding="utf-8"))["diagnostics"]
        unused = [item for item in diagnostics if item["code"] == "Scene.Script.CapabilityUnused"]
        assert unused and unused[0]["severity"] == "Warning"
        assert "Runtime.Exit" in unused[0]["message"]

        manifest = json.loads((content / "manifests" / "current.json").read_text(encoding="utf-8"))
        record = next(item for item in manifest["artifacts"] if item["artifactType"] == "runtime.scene")
        runtime_scene = json.loads((content / record["path"]).read_text(encoding="utf-8"))
        compiled_attachment = next(component for entity in runtime_scene["payload"]["entities"]
                                   for component in entity["components"] if component["type"] == "BehaviorAttachment")
        assert "Runtime.Exit" not in compiled_attachment["requiredCapabilities"]
