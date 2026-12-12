// SPDX-License-Identifier: MPL-2.0
using Godot;

public partial class Mover : Node3D
{
    public override void _Process(double delta)
    {
        var p = Position;
        p.X += (float)delta;
        Position = p;
    }
}
