# SPDX-License-Identifier: MPL-2.0
# ProfileZones.cpp is the only file that sees Tracy.
set(_saga_core_profiling_deps)
if(SAGA_ENABLE_TRACY)
    list(APPEND _saga_core_profiling_deps Tracy::TracyClient)
endif()

saga_add_runtime_module(Core
    MODULE_DIR Engine/Source/Runtime/Core
    TARGET SagaEngine
    SOURCES
        Private/SagaEngine/Core/Application/Application.cpp
        Private/SagaEngine/Core/Memory/ArenaAllocator.cpp
        Private/SagaEngine/Core/Memory/MemoryTracker.cpp
        Private/SagaEngine/Core/Modules/ModuleManager.cpp
        Private/SagaEngine/Core/Modules/ModuleRegistry.cpp
        Private/SagaEngine/Core/Platform/ErrorText.cpp
        Private/SagaEngine/Core/Platform/ProcessPaths.cpp
        Private/SagaEngine/Core/Platform/ProductProcess.cpp
        Private/SagaEngine/Core/Profiling/ProfileZones.cpp
        Private/SagaEngine/Core/Profiling/Profiler.cpp
        Private/SagaEngine/Core/Subsystem/SubsystemManager.cpp
        Private/SagaEngine/Core/Threading/JobSystem.cpp
        Private/SagaEngine/Core/Threading/TaskGraph.cpp
        Private/SagaEngine/Core/Time/Time.cpp
        Public/SagaEngine/Core/Application/Application.h
        Public/SagaEngine/Core/Encoding/VarInt.h
        Public/SagaEngine/Core/Events/EventBus.h
        Public/SagaEngine/Core/Memory/ArenaAllocator.h
        Public/SagaEngine/Core/Memory/MemoryTracker.h
        Public/SagaEngine/Core/Memory/PoolAllocator.h
        Public/SagaEngine/Core/Modules/IModule.h
        Public/SagaEngine/Core/Modules/ModuleManager.h
        Public/SagaEngine/Core/Modules/ModuleRegistry.h
        Public/SagaEngine/Core/Platform/ErrorText.h
        Public/SagaEngine/Core/Platform/ProcessPaths.h
        Public/SagaEngine/Core/Platform/ProductProcess.h
        Public/SagaEngine/Core/Profiling/GpuProfileTimeline.h
        Public/SagaEngine/Core/Profiling/Profiler.h
        Public/SagaEngine/Core/Profiling/ProfilerMacros.h
        Public/SagaEngine/Core/Subsystem/ISubsystem.h
        Public/SagaEngine/Core/Subsystem/SubsystemManager.h
        Public/SagaEngine/Core/Threading/AtomicCounter.h
        Public/SagaEngine/Core/Threading/CacheLine.h
        Public/SagaEngine/Core/Threading/JobSystem.h
        Public/SagaEngine/Core/Threading/SpinLock.h
        Public/SagaEngine/Core/Threading/TaskGraph.h
        Public/SagaEngine/Core/Time/Time.h
    PRIVATE_DEPS
        ${_saga_core_profiling_deps}
)

saga_register_module_tests(Core
    MODULE_DIR Engine/Source/Runtime/Core
    LINK_TARGET SagaEngine
    PRIVATE_DEPS SagaCoreLog
    LABELS "unit;runtime;core"
    SOURCES
        Tests/ErrorTextTests.cpp
        Tests/ProcessPathsTests.cpp
        Tests/ProductProcessTests.cpp
        Tests/ProfilerMacrosTests.cpp
        Tests/ProfilerTests.cpp
        Tests/StaticModuleLifecycleTests.cpp
)

saga_add_runtime_module(Core
    MODULE_DIR Engine/Source/Runtime/Core
    TARGET SagaCoreLog
    SOURCES
        Private/SagaEngine/Core/Log/AsyncLogQueue.cpp
        Private/SagaEngine/Core/Log/ConsoleLogSink.cpp
        Private/SagaEngine/Core/Log/CrashHandler.cpp
        Private/SagaEngine/Core/Log/FileLogSink.cpp
        Private/SagaEngine/Core/Log/Log.cpp
        Private/SagaEngine/Core/Log/LogFormatter.cpp
        Private/SagaEngine/Core/Log/LogFormatter.hpp
        Private/SagaEngine/Core/Log/LogRotation.cpp
        Private/SagaEngine/Core/Log/Logger.cpp
        Public/SagaEngine/Core/Log/AsyncLogQueue.h
        Public/SagaEngine/Core/Log/ConsoleLogSink.hpp
        Public/SagaEngine/Core/Log/CrashHandler.h
        Public/SagaEngine/Core/Log/FileLogSink.hpp
        Public/SagaEngine/Core/Log/Log.h
        Public/SagaEngine/Core/Log/LogCategories.h
        Public/SagaEngine/Core/Log/LogEvent.hpp
        Public/SagaEngine/Core/Log/LogRotation.h
        Public/SagaEngine/Core/Log/LogSink.hpp
        Public/SagaEngine/Core/Log/Logger.hpp
)
