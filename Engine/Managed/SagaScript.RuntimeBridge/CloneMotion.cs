// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public sealed partial class ScriptClone
{
    private CloneClip? tape;
    private bool ground;

    private Vector3 Plane(float angle, float radius)
    {
        float x = MathF.Cos(angle) * radius, y = MathF.Sin(angle) * radius;
        return ground ? new Vector3(x, 0, y) : new Vector3(x, y, 0);
    }

    [SagaBlock("use the XZ ground for clone formations", Category = "Motion")]
    public void Ground() => ground = true;

    [SagaBlock("use the XY plane for clone formations", Category = "Motion")]
    public void SideView() => ground = false;

    [SagaBlock("make {count} images of me in {group}", Category = "Looks",
        Description = "Images keep their look without behaviors, physics or gameplay triggers.")]
    public void Visuals(int count = 8, string group = "wings") => Make(Body, count, group, CloneKind.Image);

    [SagaBlock("orbit images in {group} at radius {radius}", Category = "Motion")]
    public void Orbit(string group = "wings", float radius = 2) => Arrange(group, CloneMotion.Orbit, radius);

    [SagaBlock("spin images in {group} into a double spiral of radius {radius}", Category = "Motion")]
    public void Spiral(string group = "wings", float radius = 2) => Arrange(group, CloneMotion.Spiral, radius);

    [SagaBlock("line up images in {group} in a V with spacing {spacing}", Category = "Motion")]
    public void Wedge(string group = "wings", float spacing = 1) => Arrange(group, CloneMotion.Wedge, spacing);

    [SagaBlock("mirror three images in {group} across {target}", Category = "Motion",
        Description = "Use three images. Reflect their positions around the two axes through the named pivot.")]
    public void MirrorXY(string group = "wings", string target = "Mirror")
    {
        var pivot = script.Context.World.Find(target);
        if (!pivot.IsValid) { Refuse("The mirror pivot is missing."); return; }
        Arrange(group, CloneMotion.Mirror, 0, pivot.EntityHandle);
    }

    [SagaBlock("make images in {group} follow {gap} seconds apart", Category = "Motion")]
    public void Trail(string group = "wings", float gap = 0.25f) => Arrange(group, CloneMotion.Trail, gap);

    [SagaBlock("draw my last {seconds} seconds with {group} over {duration} seconds", Category = "Motion",
        Description = "Spread the images evenly along the path I flew, then hold that shape.")]
    public void Draw(string group = "wings", float seconds = 4, float duration = 0.6f)
    {
        if (tape == null || !float.IsFinite(seconds) || seconds <= 0 || seconds > tape.Duration ||
            !float.IsFinite(duration) || duration < 0)
        { Refuse("Remember the path first and use a non-negative transition time."); return; }
        var images = owned.Where(item => item.Group == group && item.Kind == CloneKind.Image && Alive(item)).ToArray();
        if (images.Length == 0) { Refuse("Choose a group of images to draw a path."); return; }
        var points = tape.Slice(seconds).Points(images.Length);
        if (points.Length == 0) { Refuse("Move while recording to draw a path."); return; }
        for (int i = 0; i < images.Length; ++i)
        {
            var item = images[i];
            item.From = item.Body.Position;
            item.To = points[i];
            item.Parameter = duration;
            item.Started = item.Age;
            item.Motion = duration > 0 ? CloneMotion.Draw : CloneMotion.Free;
            if (duration == 0) item.Body.Position = item.To;
        }
    }

    [SagaBlock("stop moving the images in {group}", Category = "Motion")]
    public void Release(string group = "wings") => Arrange(group, CloneMotion.Free, 0);

    [SagaBlock("make images in {group} match my color", Category = "Looks")]
    public void LinkColor(string group = "wings")
    {
        foreach (var item in owned)
            if (item.Group == group && item.Kind == CloneKind.Image) item.LinkedColor = true;
    }

    private void Arrange(string group, CloneMotion motion, float parameter, long pivot = 0)
    {
        if (!float.IsFinite(parameter) || parameter < 0 || parameter > 10000)
        { Refuse("Choose a non-negative formation size up to 10000."); return; }
        int total = 0;
        foreach (var item in owned)
            if (item.Kind == CloneKind.Image && item.Group == group && Alive(item)) ++total;
        if (total == 0 || (motion == CloneMotion.Mirror && total != 3))
        { Refuse("Select an image group. A mirror needs exactly three images."); return; }
        if (motion == CloneMotion.Trail)
        {
            float duration = parameter * total;
            if (duration > 12 || parameter == 0) { Refuse("The trail must fit in 12 seconds."); return; }
            if (tape == null || tape.Duration < duration) Remember(duration);
        }
        int i = 0;
        foreach (var item in owned)
        {
            if (item.Kind != CloneKind.Image || item.Group != group || !Alive(item)) continue;
            item.Index = i++;
            item.Total = total;
            item.Motion = motion;
            item.Parameter = parameter;
            item.Pivot = pivot == 0 ? GameObject.Invalid : Object(pivot);
        }
    }

    [SagaBlock("remember my last {seconds} seconds", Category = "Motion",
        Description = "One shared pose recording for echoes and trails. Start with up to 12 seconds.")]
    public void Remember(float seconds = 4)
    {
        if (!float.IsFinite(seconds) || seconds <= 0 || seconds > 12)
        { Refuse("Remember between 0 and 12 seconds."); return; }
        if (tape != null && tape.Duration >= seconds) return;
        tape = tape?.Slice(seconds) ?? new CloneClip(seconds);
        tape.Append(ClonePose.Read(Body, elapsed));
    }

    [SagaBlock("loop my last {seconds} seconds in {group}", Category = "Motion")]
    public void Loop(float seconds = 4, string group = "echo") => Echo(seconds, group, CloneMotion.Loop);

    [SagaBlock("play my last {seconds} seconds backwards in {group}", Category = "Motion")]
    public void Reverse(float seconds = 4, string group = "echo") => Echo(seconds, group, CloneMotion.Reverse);

    [SagaBlock("play my last {seconds} seconds once in {group}", Category = "Motion")]
    public void Once(float seconds = 4, string group = "echo") => Echo(seconds, group, CloneMotion.Once);

    private void Echo(float seconds, string group, CloneMotion motion)
    {
        if (tape == null || !float.IsFinite(seconds) || seconds <= 0 || seconds > tape.Duration)
        { Refuse("Start remembering enough seconds before leaving an echo."); return; }
        if (!Make(Body, 1, group, CloneKind.Echo)) return;
        var item = owned[^1];
        item.Clip = tape.Slice(seconds);
        item.Motion = motion;
        if (motion == CloneMotion.Once) item.Expires = seconds;
        ShowEcho(item, Last);
    }

    [SagaBlock("if an echo in {group} is near {target} within {radius}", Category = "Control",
        Description = "Use this for pressure plates. Images never trigger the test.")]
    public bool EchoNear(string group = "echo", string target = "Plate", float radius = 1)
    {
        if (!float.IsFinite(radius) || radius < 0) return false;
        var plate = script.Context.World.Find(target);
        if (!plate.IsValid) return false;
        var point = plate.WorldPosition;
        foreach (var item in owned)
            if (item.Kind == CloneKind.Echo && item.Group == group && Alive(item) &&
                Vector3.Distance(item.Body.WorldPosition, point) <= radius) return true;
        return false;
    }

    [SagaBlock("give my newest echo in {group} a body in {bodies}", Category = "Game",
        Description = "Start a live clone at the echo's current pose. The echo keeps playing.")]
    public void Branch(string group = "echo", string bodies = "clones") => Fork(group, bodies, false);

    [SagaBlock("step into my newest echo in {group} as a body in {bodies}", Category = "Game",
        Description = "The original hands control to a live copy at the recorded pose. Use if I have control for input.")]
    public void StepInto(string group = "echo", string bodies = "clones") => Fork(group, bodies, true);

    private void Fork(string group, string bodies, bool transfer)
    {
        if (transfer && IsClone) { Refuse("Only the original can hand control to an echo."); return; }
        for (int i = owned.Count - 1; i >= 0; --i)
        {
            var item = owned[i];
            if (item.Group != group || item.Kind != CloneKind.Echo || !Alive(item)) continue;
            var pose = ClonePose.Read(item.Body, 0);
            // Reserve a body first. A full family or an exhausted frame must not erase the tape.
            if (!Make(Body, 1, bodies, CloneKind.Body)) return;
            Place(Last, pose);
            if (transfer)
            {
                family.Control = Last.EntityHandle;
                Remove(item);
            }
            return;
        }
        Refuse("No echo is playing in that group.");
    }

    private static void Place(GameObject body, ClonePose pose)
    {
        body.Position = pose.Position;
        body.Rotation = pose.Rotation;
    }

    private static void ShowEcho(CloneMember item, GameObject body)
    {
        var clip = item.Clip!;
        var t = item.Age % clip.Duration;
        double when = item.Motion == CloneMotion.Reverse ? clip.End - t : clip.End - clip.Duration + t;
        Place(body, clip.Sample(when));
    }

    private void MoveImage(CloneMember item, GameObject body, Vector3 centre)
    {
        if (item.LinkedColor) body.Color = Body.Color;
        if (item.Motion == CloneMotion.Free) return;
        if (item.Motion == CloneMotion.Draw)
        {
            float t = Math.Clamp((float)((item.Age - item.Started) / item.Parameter), 0f, 1f);
            body.Position = Vector3.Lerp(item.From, item.To, t * t * (3 - 2 * t));
            if (t == 1) item.Motion = CloneMotion.Free;
            return;
        }
        float u = (item.Index + .5f) / item.Total;
        float size = item.Parameter;
        float time = (float)(elapsed % (Math.PI * 200));
        switch (item.Motion)
        {
            case CloneMotion.Orbit:
                body.Position = centre + Plane(time + MathF.Tau * item.Index / item.Total, size);
                break;
            case CloneMotion.Spiral:
                body.Position = centre + Plane(time * 1.6f + item.Index % 2 * MathF.PI + u * 5.2f,
                    size * (.3f + .7f * u));
                break;
            case CloneMotion.Wedge:
                float distance = (1 + item.Index / 2) * size;
                float side = item.Index % 2 == 0 ? -distance : distance;
                body.Position = centre + (ground ? new Vector3(side, 0, distance) : new Vector3(side, -distance, 0));
                break;
            case CloneMotion.Mirror:
                var mirror = item.Pivot;
                if (!mirror.IsValid) { item.Motion = CloneMotion.Free; break; }
                var pivot = mirror.Position;
                body.Position = new Vector3(item.Index == 1 ? centre.X : 2 * pivot.X - centre.X,
                    item.Index == 0 ? centre.Y : 2 * pivot.Y - centre.Y, centre.Z);
                break;
            case CloneMotion.Trail:
                if (tape != null) Place(body, tape.Sample(tape.End - (item.Index + 1) * size));
                break;
        }
    }

    internal void EndStep()
    {
        if (detached || (owned.Count == 0 && tape == null) || !Body.IsValid) return;
        if (tape != null) tape.Append(ClonePose.Read(Body, elapsed));
        Vector3? centre = null;
        foreach (var item in owned)
        {
            if (item.Kind != CloneKind.Image || !Alive(item)) continue;
            if (item.Motion == CloneMotion.Free && !item.LinkedColor) continue;
            centre ??= Body.Position;
            MoveImage(item, item.Body, centre.Value);
        }
    }

    internal GameObject At(string group, int slot) => Member(group, slot)?.Body ?? GameObject.Invalid;

    internal Vector3 PositionAgo(float seconds) =>
        tape != null && float.IsFinite(seconds) ? tape.Sample(tape.End - Math.Max(0, seconds)).Position : Body.Position;
}
