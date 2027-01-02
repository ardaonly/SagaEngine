// SPDX-License-Identifier: MPL-2.0
using System;
using SagaEngine.Scripting;

namespace StarterArena;

public sealed class Moving : SagaBehavior
{
    private TweenHandle motion = null!;

    public override void OnStart()
    {
        motion = Tween.MoveTo(0, 8, 0, 1).Ease(TweenEase.InOut).PingPong().Loop();
        Tween.RotateTo(0, 90, 0, 1);
        Tween.ScaleTo(3, 3, 3, 1);
        Tween.FadeOut(1);
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Time.Frame == 1)
        {
            Tween.PauseAll();
            if (!motion.IsPaused || Tween.IsPlaying()) throw new Exception("pause");
        }
        if (Time.Frame == 2) Tween.ResumeAll();
        if (Time.Frame == 3)
        {
            if (Tween.MoveBy(0, float.NaN, 0, 1).IsPlaying || !motion.IsPlaying)
                throw new Exception("invalid destination replaced motion");
            Tween.MoveBy(2, 0, 0, 0.5f);
            if (motion.IsPlaying || motion.IsComplete) throw new Exception("replacement");
        }
        if (Time.Frame == 4) Tween.FadeIn(0);
        if (Time.Frame == 5)
        {
            if (Tween.IsPlaying()) throw new Exception("unfinished motion");
            Tween.RotateBy(0, 360, 0, 1).Loop();
        }
    }
}

public sealed class Fading : SagaBehavior
{
    public override void OnStart() => Tween.FadeTo(0.5f, 1);
}

public sealed class Numbers : SagaBehavior
{
    private TweenHandle pulse = null!;
    private TweenHandle meter = null!;

    public override void OnStart()
    {
        pulse = Tween.Number(0, 10, 1).Ease(TweenEase.In).PingPong().Loop(3);
        meter = Tween.Number(100, 0, 1).Ease(TweenEase.Out);
        if (Tween.Number(0, 42, 0).Value != 42 || Tween.Number(0, 1, -1).IsPlaying)
            throw new Exception("duration");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Time.Frame == 1)
        {
            if (pulse.Value != 2.5f || meter.Value != 25) throw new Exception("easing");
            meter.Pause();
        }
        if (Time.Frame == 2)
        {
            if (pulse.Value != 10 || meter.Value != 25) throw new Exception("turnaround or pause");
            meter.Resume();
        }
        if (Time.Frame == 3 && (pulse.Value != 2.5f || !meter.IsComplete || meter.Value != 0))
            throw new Exception("frame crossing several turns");
        if (Time.Frame == 4)
        {
            if (pulse.Value != 0 || !pulse.IsComplete || Tween.IsPlaying()) throw new Exception("end");
            pulse = Tween.Number(0, 10, 1);
            Tween.SmoothLast();
            Tween.PingPongLast();
            Tween.LoopLast();
        }
        if (Time.Frame == 5)
        {
            if (pulse.Value != 1.5625f || !pulse.IsPlaying) throw new Exception("block modifiers");
            Tween.StopAll();
            if (pulse.IsPlaying || Tween.IsPlaying()) throw new Exception("stop");
        }
    }
}
