// SPDX-License-Identifier: MPL-2.0
using System;
using SagaEngine.Scripting;

namespace StarterArena;

public sealed class Family : SagaBehavior
{
    private int step, born, removed, empty;

    public override void OnStart()
    {
        if (Clone.IsClone) throw new Exception("A clone ran the original start.");
        Clone.Remember(1);
        Clone.Seed("charge", 7);
        Clone.Split("parts", 2, "health", 9);
        Clone.Visuals(3, "wings");
        Clone.Orbit("wings", 2);
        Clone.Send("parts", "blink", 0);
    }

    public override void OnCloneStart()
    {
        if (Clone.InGroup("pilot")) return;
        if (!Clone.IsClone || Clone.Generation != 1 || !Clone.InGroup("parts") ||
            Clone.Value("charge") != 7 || Clone.Value("health") != 6 - Clone.Slot)
            throw new Exception("The family was not available at clone start.");
        Clone.SetValue("charge", Clone.Slot);
        Clone.Create();
        if (Clone.LastError.Length == 0) throw new Exception("A nested clone escaped the default depth.");
    }

    public override void OnCloneCreated() => ++born;
    public override void OnCloneRemoved() => ++removed;
    public override void OnCloneGroupEmpty()
    {
        if (Clone.EventIs("parts")) ++empty;
    }
    public override void OnCloneSignal()
    {
        if (Clone.SignalIs("blink")) Clone.SetValue("seen", 1);
    }

    public override void OnUpdate(float dt)
    {
        if (Clone.IsClone)
        {
            if (Clone.InGroup("pilot") && !Clone.HasControl()) throw new Exception("Missing control.");
            return;
        }
        ++step;
        if (step == 1)
        {
            if (born != 5 || Clone.Sum("parts", "charge") != 3 || Clone.Count("wings") != 3)
                throw new Exception("Creation or private values.");
            Self.Position = new Vector3(2, 0, 0);
        }
        if (step == 2)
        {
            if (Clone.Sum("parts", "seen") != 2) throw new Exception("Signal delivery.");
            Clone.Draw("wings", 0.5f, 0);
            Clone.Loop(0.5f, "echo");
            Clone.Reverse(0.5f, "back");
            Clone.Gather("parts", "health");
            if (Clone.Collected != 9 || !Clone.IsEmpty("parts")) throw new Exception("Gather.");
            Self.Position = new Vector3(4, 0, 0);
        }
        if (step == 3)
        {
            if (empty != 1 || removed != 2 || born != 7) throw new Exception("Lifecycle events.");
            Clone.Expire("wings", 0.25f);
        }
        if (step == 4)
        {
            if (!Clone.IsEmpty("wings")) throw new Exception("Group expiry.");
            Clone.StepInto("echo", "pilot");
            if (!Clone.HasControl() || !Clone.IsEmpty("echo") || Clone.Count("pilot") != 1)
                throw new Exception("Transfer must defer control until the next tick.");
            Clone.Clear("back");
        }
        if (step == 5)
        {
            if (Clone.HasControl()) throw new Exception("Two controlled bodies.");
            Clone.Clear("pilot");
        }
    }
}

public sealed class OnlyCloneEvent : SagaBehavior
{
    public override void OnCloneStart() => Clone.DeleteAfter(2);
}
