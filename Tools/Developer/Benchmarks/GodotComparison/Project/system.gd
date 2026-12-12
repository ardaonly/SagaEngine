# SPDX-License-Identifier: MPL-2.0
extends Node
# One pass over every object, like Saga's QueryMoverBenchmarkSystem.
var targets: Array[Node3D] = []
func _process(delta: float) -> void:
	for target in targets:
		target.position.x += delta
