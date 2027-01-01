# SPDX-License-Identifier: MPL-2.0
"""The Physics package's commands reach the engine's bodies."""
from __future__ import annotations

from .support.environment import *
from .support.worker import *


def test_physics_package_calls_ask_for_physics() -> None:
    """Without the capability the engine refused every Physics call silently."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        project = root / "StarterArena"
        shutil.copytree(STARTER_ROOT, project, ignore=shutil.ignore_patterns("Build"))
        manifest_path = project / "StarterArena.sagaproj"
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        manifest["dependencies"].append({"modules": ["physics.highlevel"],
                                         "packageId": "com.saga.physics", "version": "0.0.11"})
        manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        (project / "Scripts" / "Bouncer.cs").write_text(
            """// SPDX-License-Identifier: MIT
using SagaEngine.Scripting;
namespace StarterArena;
public sealed class Bouncer : SagaBehavior
{
    public override void OnStart() => Physics.UseGravity(true);
    public override void OnUpdate(float dt)
    {
        if (Physics.IsOnGround()) Physics.Jump(1);
        Physics.PushTowards("Goal", 2);
    }
}
""", encoding="utf-8")
        request = prepare_worker_request(root / "work", project, root / "output", "physics-capability")
        result = run_cli("worker", "--request", str(request[0]), "--result", str(request[1]),
                         "--progress", str(request[2]))
        assert result.returncode == 0, result.stderr + result.stdout
        _, artifacts = read_current_artifacts(root / "output")
        behaviors = {item["declaringType"]: item for item in
                     json.loads(artifacts["scripts.behaviors"])["behaviors"]}
        bouncer = behaviors["StarterArena.Bouncer"]
        assert "World.Physics.ReadWrite" in bouncer["capabilities"]
        assert "World.Transform.ReadWrite" in bouncer["capabilities"]
        assert bouncer["entityIds"] == ["Goal"]


TESTS = (test_physics_package_calls_ask_for_physics,)
