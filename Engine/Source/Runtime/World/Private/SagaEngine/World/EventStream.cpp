// SPDX-License-Identifier: MPL-2.0
/// @file EventStream.cpp
/// @brief Append-only event log implementation with disk persistence.

#include "SagaEngine/World/EventStream.h"
#include "SagaEngine/Core/Log/Log.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <atomic>
#ifdef _WIN32
#include <io.h>
#endif
#include <cstring>

#if defined(_WIN32)
    #include <windows.h>
    #include <fileapi.h>
#else
    #include <cstdio>
    #include <unistd.h>
    #include <fcntl.h>
#endif

namespace SagaEngine::World {

static constexpr const char* kTag = "EventStream";

namespace {
constexpr uint16_t kGenerationFlag = 0x8000;
constexpr size_t kLegacyHeader = 3 * sizeof(uint64_t) + 3 * sizeof(uint16_t) + 3 * sizeof(uint32_t);
constexpr size_t kEventHeaderSize = kLegacyHeader + sizeof(uint16_t);

bool Sync(FILE* file)
{
    if (std::fflush(file) != 0) return false;
#ifdef _WIN32
    return _commit(_fileno(file)) == 0;
#else
    return ::fsync(fileno(file)) == 0;
#endif
}

bool ReadFileBytes(const std::string& name, std::vector<uint8_t>& data)
{
    std::ifstream in(name, std::ios::binary | std::ios::ate);
    if (!in || in.tellg() < 0) return false;
    data.resize(static_cast<size_t>(in.tellg()));
    in.seekg(0);
    return in && (data.empty() || in.read(reinterpret_cast<char*>(data.data()), data.size()));
}
} // namespace

EventStream::EventStream(const EventStreamConfig& config)
    : m_logPath(config.logPath ? config.logPath : "events.log")
    , m_snapshotPath(config.snapshotPath ? config.snapshotPath : "snapshot.bin")
    , m_retainedEvents(config.retainedEvents)
    , m_retainedSnapshots(config.retainedSnapshots)
    , m_flushThreshold(std::max<size_t>(1, config.flushBytes))
    , m_fsyncOnFlush(config.fsyncOnFlush)
{
}

EventStream::~EventStream()
{
    if (!Close() && m_fileHandle) std::fclose(static_cast<FILE*>(m_fileHandle));
}

// ─── In-memory event ops ──────────────────────────────────────────────────────

void EventStream::Append(WorldEvent evt) noexcept
{
    m_lastSequence++;
    evt.sequence = m_lastSequence;

    // Buffer to disk if file is open.
    if (m_fileHandle)
    {
        auto serialized = SerializeEvent(evt);
        m_writeBuffer.insert(m_writeBuffer.end(),
                              serialized.begin(), serialized.end());

        if (m_writeBuffer.size() >= m_flushThreshold)
            FlushPending();
    }

    m_events.push_back(std::move(evt));
}

void EventStream::AppendBatch(const std::vector<WorldEvent>& events) noexcept
{
    m_events.reserve(m_events.size() + events.size());
    for (const auto& evt : events)
    {
        m_lastSequence++;
        WorldEvent e = evt;
        e.sequence = m_lastSequence;

        // Buffer to disk if file is open.
        if (m_fileHandle)
        {
            auto serialized = SerializeEvent(e);
            m_writeBuffer.insert(m_writeBuffer.end(),
                                  serialized.begin(), serialized.end());
        }

        m_events.push_back(std::move(e));
    }

    if (m_writeBuffer.size() >= m_flushThreshold)
        FlushPending();
}

void EventStream::TakeSnapshot(WorldSnapshot snap) noexcept
{
    snap.baseSequence = m_lastSequence;
    m_snapshots.push_back(std::move(snap));
}

const WorldSnapshot* EventStream::LatestSnapshot() const noexcept
{
    if (m_snapshots.empty())
        return nullptr;
    return &m_snapshots.back();
}

void EventStream::ReplayFromStart(EventHandlerFn handler) const noexcept
{
    for (const auto& evt : m_events)
        handler(evt);
}

void EventStream::ReplayFromSnapshot(EventHandlerFn handler) const noexcept
{
    const auto* snap = LatestSnapshot();
    if (!snap)
    {
        ReplayFromStart(std::move(handler));
        return;
    }

    // Replay events after the snapshot's base sequence.
    ReplayRange(snap->baseSequence + 1, m_lastSequence, std::move(handler));
}

void EventStream::ReplayRange(uint64_t fromSeq, uint64_t toSeq,
                                EventHandlerFn handler) const noexcept
{
    for (const auto& evt : m_events)
    {
        if (evt.sequence < fromSeq)
            continue;
        if (evt.sequence > toSeq)
            break;
        handler(evt);
    }
}

const WorldEvent* EventStream::GetEvent(uint64_t seq) const noexcept
{
    if (seq == 0 || seq > m_lastSequence)
        return nullptr;

    // Binary search would be better for large streams, but linear scan
    // is fine for < 1M events.  Production should use an index.
    for (const auto& evt : m_events)
    {
        if (evt.sequence == seq)
            return &evt;
    }
    return nullptr;
}

std::vector<WorldEvent> EventStream::GetEventsAfter(uint64_t lastSeenSeq) const noexcept
{
    std::vector<WorldEvent> out;
    out.reserve(m_events.size()); // upper bound

    for (const auto& evt : m_events)
        if (evt.sequence > lastSeenSeq) out.push_back(evt);
    return out;
}

void EventStream::ResetHistory() noexcept
{
    m_events.clear();
    m_snapshots.clear();
    m_lastSequence = 0;
    m_goodBytes = 0;
}

bool EventStream::Open(const char* path) noexcept
{
    const std::string name = path ? path : m_logPath;
    if (name.empty() || !Close()) return false;
    FILE* f = std::fopen(name.c_str(), "ab");
    if (!f) return false;
    if (std::setvbuf(f, nullptr, _IONBF, 0) != 0)
    {
        std::fclose(f);
        return false;
    }
    m_filePath = name;
    m_fileHandle = f;
    if (LoadFromFile()) return true;
    // Never append beyond an incomplete record.
    Close();
    return false;
}

bool EventStream::Close() noexcept
{
    if (!m_fileHandle) return !m_writeError;
    if (!FlushPending()) return false;
    auto* file = static_cast<FILE*>(m_fileHandle);
    m_fileHandle = nullptr;
    m_writeError = std::fclose(file) != 0;
    return !m_writeError;
}

bool EventStream::FlushPending() noexcept
{
    if (!m_fileHandle) return !m_writeError && m_writeBuffer.empty();
    auto* file = static_cast<FILE*>(m_fileHandle);
    std::clearerr(file);
    if (!m_writeBuffer.empty())
    {
        const auto count = std::fwrite(m_writeBuffer.data(), 1, m_writeBuffer.size(), file);
        m_writeBuffer.erase(m_writeBuffer.begin(), m_writeBuffer.begin() + count);
        m_needsSync = true;
    }
    m_writeError = !m_writeBuffer.empty() || std::ferror(file) ||
        (m_needsSync && (m_fsyncOnFlush ? !Sync(file) : std::fflush(file) != 0));
    if (!m_writeError) m_needsSync = false;
    return !m_writeError;
}

bool EventStream::LoadFromFile() noexcept
{
    std::vector<uint8_t> bytes;
    if (!FlushPending() || !ReadFileBytes(m_filePath.empty() ? m_logPath : m_filePath, bytes))
        return false;

    ResetHistory();
    while (m_goodBytes < bytes.size())
    {
        const auto* start = bytes.data() + m_goodBytes;
        auto record = DeserializeEvent(start, bytes.size() - m_goodBytes);
        if (!record || record->sequence != m_lastSequence + 1)
        {
            if (m_fileHandle) Close();
            return false;
        }
        uint16_t type;
        std::memcpy(&type, start + 3 * sizeof(uint64_t), sizeof(type));
        m_goodBytes += ((type & kGenerationFlag) ? kEventHeaderSize : kLegacyHeader) + record->payload.size();
        m_lastSequence = record->sequence;
        m_events.push_back(std::move(*record));
    }
    return true;
}

bool EventStream::SaveSnapshot(const WorldSnapshot& snap) noexcept
{
    if (snap.stateData.empty() || snap.stateData.size() > UINT32_MAX)
        return false;

    // Snapshot format: [baseSequence(8) | worldTick(8) | timestampUs(8) |
    //                   dataLen(4)] [data: dataLen bytes]
    static constexpr size_t kSnapHeaderSize = 28;
    std::vector<uint8_t> buffer(kSnapHeaderSize + snap.stateData.size());

    size_t off = 0;
    std::memcpy(buffer.data() + off, &snap.baseSequence, 8); off += 8;
    std::memcpy(buffer.data() + off, &snap.worldTick, 8);    off += 8;
    std::memcpy(buffer.data() + off, &snap.timestampUs, 8);  off += 8;
    uint32_t dataLen = static_cast<uint32_t>(snap.stateData.size());
    std::memcpy(buffer.data() + off, &dataLen, 4);           off += 4;
    std::memcpy(buffer.data() + off, snap.stateData.data(), snap.stateData.size());

    if (!FlushPending() || m_snapshotPath.empty()) return false;
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto type = fs::symlink_status(m_snapshotPath, ec).type();
    if (type != fs::file_type::not_found && type != fs::file_type::regular) return false;

    static std::atomic<uint64_t> next{0};
#ifdef _WIN32
    const auto pid = GetCurrentProcessId();
#else
    const auto pid = getpid();
#endif
    const auto tmp = m_snapshotPath + ".tmp-" + std::to_string(pid) + "-" + std::to_string(next++);
    FILE* f = std::fopen(tmp.c_str(), "wbx");
    if (!f) return false;
    bool ok = std::fwrite(buffer.data(), 1, buffer.size(), f) == buffer.size() && Sync(f);
    if (std::fclose(f) != 0) ok = false;
#ifdef _WIN32
    if (ok) ok = MoveFileExA(tmp.c_str(), m_snapshotPath.c_str(),
                              MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    if (ok) ok = std::rename(tmp.c_str(), m_snapshotPath.c_str()) == 0;
#endif
    if (!ok)
    {
        std::remove(tmp.c_str());
        return false;
    }
    if (m_retainedSnapshots && m_snapshots.size() > m_retainedSnapshots)
        m_snapshots.erase(m_snapshots.begin(), m_snapshots.end() - m_retainedSnapshots);
    if (m_fileHandle && m_retainedEvents && m_events.size() > m_retainedEvents)
    {
        auto end = m_events.end() - m_retainedEvents;
        m_events.erase(m_events.begin(), std::find_if(m_events.begin(), end,
            [&](const auto& e) { return e.sequence > snap.baseSequence; }));
    }
    return true;
}

std::optional<WorldSnapshot> EventStream::LoadLatestSnapshot() const noexcept
{
    std::vector<uint8_t> buffer;
    if (!ReadFileBytes(m_snapshotPath, buffer) || buffer.size() < 28) return std::nullopt;

    WorldSnapshot snap;
    size_t off = 0;
    std::memcpy(&snap.baseSequence, buffer.data() + off, 8); off += 8;
    std::memcpy(&snap.worldTick,    buffer.data() + off, 8); off += 8;
    std::memcpy(&snap.timestampUs,  buffer.data() + off, 8); off += 8;
    uint32_t dataLen = 0;
    std::memcpy(&dataLen, buffer.data() + off, 4);           off += 4;

    if (dataLen == 0 || dataLen != buffer.size() - off)
        return std::nullopt;

    snap.stateData.assign(buffer.data() + off, buffer.data() + off + dataLen);
    return snap;
}

// ─── Serialization helpers ────────────────────────────────────────────────────

std::vector<uint8_t> EventStream::SerializeEvent(const WorldEvent& evt) const noexcept
{
    std::vector<uint8_t> out(kEventHeaderSize + evt.payload.size());
    size_t off = 0;

    std::memcpy(out.data() + off, &evt.sequence, 8);    off += 8;
    std::memcpy(out.data() + off, &evt.worldTick, 8);   off += 8;
    std::memcpy(out.data() + off, &evt.timestampUs, 8); off += 8;

    uint16_t typeVal = static_cast<uint16_t>(evt.type) | kGenerationFlag;
    std::memcpy(out.data() + off, &typeVal, 2);         off += 2;

    int16_t cx = evt.cellId.worldX;
    int16_t cz = evt.cellId.worldZ;
    std::memcpy(out.data() + off, &cx, 2);              off += 2;
    std::memcpy(out.data() + off, &cz, 2);              off += 2;

    std::memcpy(out.data() + off, &evt.entityId, 4);    off += 4;
    std::memcpy(out.data() + off, &evt.data, 4);        off += 4;

    uint32_t payloadLen = static_cast<uint32_t>(evt.payload.size());
    std::memcpy(out.data() + off, &payloadLen, 4);      off += 4;

    std::memcpy(out.data() + off, &evt.cellId.gen, 2); off += 2;
    if (!evt.payload.empty())
    {
        std::memcpy(out.data() + off, evt.payload.data(), evt.payload.size());
    }

    return out;
}

std::optional<WorldEvent> EventStream::DeserializeEvent(
    const uint8_t* data, size_t size) noexcept
{
    if (size < kLegacyHeader)
        return std::nullopt;

    WorldEvent evt;
    size_t off = 0;

    std::memcpy(&evt.sequence,    data + off, 8); off += 8;
    std::memcpy(&evt.worldTick,   data + off, 8); off += 8;
    std::memcpy(&evt.timestampUs, data + off, 8); off += 8;

    uint16_t typeVal = 0;
    std::memcpy(&typeVal, data + off, 2); off += 2;
    evt.type = static_cast<WorldEventType>(typeVal & ~kGenerationFlag);

    int16_t cx = 0, cz = 0;
    std::memcpy(&cx, data + off, 2); off += 2;
    std::memcpy(&cz, data + off, 2); off += 2;
    evt.cellId.worldX = cx;
    evt.cellId.worldZ = cz;
    evt.cellId.gen = 0;

    std::memcpy(&evt.entityId, data + off, 4); off += 4;
    std::memcpy(&evt.data,     data + off, 4); off += 4;

    uint32_t payloadLen = 0;
    std::memcpy(&payloadLen, data + off, 4); off += 4;

    if (typeVal & kGenerationFlag)
    {
        if (size < kEventHeaderSize) return std::nullopt;
        std::memcpy(&evt.cellId.gen, data + off, 2);
        off += 2;
    }
    if (payloadLen > size - off)
        return std::nullopt; // Incomplete payload.

    if (payloadLen > 0)
    {
        evt.payload.assign(data + off, data + off + payloadLen);
    }

    return evt;
}

} // namespace SagaEngine::World
