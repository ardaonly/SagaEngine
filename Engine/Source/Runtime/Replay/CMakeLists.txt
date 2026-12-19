# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Replay
    MODULE_DIR Engine/Source/Runtime/Replay
    TARGET SagaEngine
    SOURCES
        Private/SagaEngine/Replay/Ghost.cpp
        Private/SagaEngine/Replay/MultiplayerRecording.cpp
        Private/SagaEngine/Replay/PlaybackTime.h
        Private/SagaEngine/Replay/RecordingIO.cpp
        Private/SagaEngine/Replay/ReplayComparison.cpp
        Private/SagaEngine/Replay/ReplayPreview.cpp
        Private/SagaEngine/Replay/ReplayTest.cpp
        Private/SagaEngine/Replay/WorldPlayback.cpp
        Private/SagaEngine/Replay/WorldRecording.cpp
        Public/SagaEngine/Replay/Detail/RecordingIO.h
        Public/SagaEngine/Replay/DesyncTimeline.h
        Public/SagaEngine/Replay/Ghost.h
        Public/SagaEngine/Replay/MultiplayerRecording.h
        Public/SagaEngine/Replay/SparseTimeline.h
        Public/SagaEngine/Replay/ReplayComparison.h
        Public/SagaEngine/Replay/ReplayPreview.h
        Public/SagaEngine/Replay/ReplayTest.h
        Public/SagaEngine/Replay/WorldPlayback.h
        Public/SagaEngine/Replay/WorldRecording.h
)

saga_register_module_tests(Replay
    MODULE_DIR Engine/Source/Runtime/Replay
    LINK_TARGET SagaEngine
    SOURCES
        Tests/DesyncTimelineTests.cpp
        Tests/GhostTests.cpp
        Tests/MultiplayerRecordingTests.cpp
        Tests/ReplayComparisonTests.cpp
        Tests/ReplayTestTests.cpp
        Tests/SparseTimelineTests.cpp
        Tests/WorldPlaybackTests.cpp
        Tests/WorldRecordingTests.cpp
    LABELS unit runtime replay
)
