# SPDX-License-Identifier: MPL-2.0
extends Node
# Usage: godot --headless --path . -- <mode> [count]
# Prints the best-of-5 mean process time per frame, as Saga's perf test does.
const FRAMES := 100
const ROUNDS := 5
const WARMUP_MSEC := 600

const SCRIPTS := {
	"none": "",
	"gd_empty": "res://empty.gd",
	"gd_mover": "res://mover.gd",
	"cs_empty": "res://Empty.cs",
	"cs_mover": "res://Mover.cs",
	"gd_system": "",
	"cs_system": "",
}

func _ready() -> void:
	Engine.max_fps = 0
	var args := OS.get_cmdline_user_args()
	var mode: String = args[0] if args.size() > 0 else "gd_mover"
	var count: int = int(args[1]) if args.size() > 1 else 1000
	var per_object: Script = load(SCRIPTS[mode]) if SCRIPTS[mode] != "" else null
	var targets: Array[Node3D] = []
	for i in count:
		var node := Node3D.new()
		if per_object != null:
			node.set_script(per_object)
		add_child(node)
		targets.append(node)
	if mode == "gd_system":
		var system := Node.new()
		system.set_script(load("res://system.gd"))
		system.targets = targets
		add_child(system)
	elif mode == "cs_system":
		var system := Node.new()
		system.set_script(load("res://MoverSystem.cs"))
		system.Targets = targets
		add_child(system)
	_measure(mode, count)

func _measure(mode: String, count: int) -> void:
	var start := Time.get_ticks_msec()
	while Time.get_ticks_msec() - start < WARMUP_MSEC:
		await get_tree().process_frame
	var best := INF
	for round in ROUNDS:
		var total := 0.0
		for frame in FRAMES:
			await get_tree().process_frame
			total += Performance.get_monitor(Performance.TIME_PROCESS)
		best = min(best, total / FRAMES)
	var ms := best * 1000.0
	print("RESULT mode=%s objects=%d ms_per_frame=%.4f ns_per_object=%.1f" % [mode, count, ms, best * 1.0e9 / max(count, 1)])
	get_tree().quit()
