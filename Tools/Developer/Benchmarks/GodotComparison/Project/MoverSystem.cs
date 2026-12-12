// SPDX-License-Identifier: MPL-2.0
using Godot;

public partial class MoverSystem : Node
{
    public Node3D[] Targets = System.Array.Empty<Node3D>();

    public override void _Process(double delta)
    {
        var step = (float)delta;
        foreach (var target in Targets)
        {
            var p = target.Position;
            p.X += step;
            target.Position = p;
        }
    }
}
