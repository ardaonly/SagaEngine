# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Audio
    MODULE_DIR Engine/Source/Runtime/Audio
    TARGET SagaEngine
    SOURCES
        Private/SagaEngine/Audio/MiniaudioPlayback.cpp
        Private/SagaEngine/Audio/MiniaudioPlayback.h
        Private/SagaEngine/Audio/AudioEngine.cpp
        Private/SagaEngine/Audio/AudioEventMapper.cpp
        Private/SagaEngine/Audio/AudioFilter.cpp
        Private/SagaEngine/Audio/PcmMixer.cpp
        Private/SagaEngine/Audio/AudioQueue.cpp
        Public/SagaEngine/Audio/AudioEngine.h
        Public/SagaEngine/Audio/AudioEvent.h
        Public/SagaEngine/Audio/AudioEventMapper.h
        Public/SagaEngine/Audio/AudioFilter.h
        Public/SagaEngine/Audio/PcmMixer.h
        Public/SagaEngine/Audio/AudioQueue.h
        Public/SagaEngine/Audio/AudioTypes.h
        Public/SagaEngine/Audio/IAudioBackend.h
    PRIVATE_DEPS miniaudio::miniaudio nlohmann_json::nlohmann_json
)

saga_register_module_tests(Audio
    MODULE_DIR Engine/Source/Runtime/Audio
    LINK_TARGET SagaEngine
    SOURCES
        Tests/AudioPipelineTests.cpp
        Tests/PcmMixerTests.cpp
        Tests/MiniaudioEngineTests.cpp
    PRIVATE_DEPS miniaudio::miniaudio
    LABELS unit runtime audio
)

# Small audio-only player for auditioning banks or rendering them without a device.
add_executable(SagaAudioPlay EXCLUDE_FROM_ALL "${SAGA_ROOT}/Tools/Audio/SagaAudioPlay.cpp")
target_compile_features(SagaAudioPlay PRIVATE cxx_std_20)
target_link_libraries(SagaAudioPlay PRIVATE SagaEngine miniaudio::miniaudio)
