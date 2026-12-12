# SPDX-License-Identifier: MPL-2.0
extends Node3D
# Same move as Saga's MoverBenchmarkScript: x += deltaTime every frame.
func _process(delta: float) -> void:
	position.x += delta
