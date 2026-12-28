// SPDX-License-Identifier: MPL-2.0
#include "ModelArchive.h"
#include "ModelPng.h"
#include "SagaEditor/Kit/ModelFormat.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QSet>
#include <QStringList>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

struct archive;
struct archive_entry;

namespace SagaEditor
{
namespace
{
constexpr qint64 kMiB = 1024 * 1024;
constexpr qint64 kArchiveLimit = 128 * kMiB;
constexpr qint64 kModelLimit = 32 * kMiB;
constexpr int kEntryLimit = 4096;
constexpr int kModelCountLimit = 512;
constexpr auto kZip = QLatin1StringView(".zip");
constexpr auto kRar = QLatin1StringView(".rar");

// Bind only the read side of libarchive. Never search the project or the
// directory containing a download for DLLs, executables or extraction tools.
QString ArchiveLibrary()
{
#ifdef Q_OS_WIN
    wchar_t folder[MAX_PATH + 1]{};
    const auto length = GetSystemDirectoryW(folder, MAX_PATH + 1);
    if (!length || length > MAX_PATH) throw std::runtime_error("Cannot locate the Windows archive reader.");
    return QString::fromWCharArray(folder) + QStringLiteral("/archiveint.dll");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("/usr/lib/libarchive.2.dylib");
#else
    return QStringLiteral("libarchive.so.13");
#endif
}

class Reader final
{
    QLibrary library{ArchiveLibrary()};
    template<class F> F Symbol(const char* name)
    {
        const auto address = library.resolve(name);
        if (!address)
            throw std::runtime_error("The system archive reader is unavailable or too old. Extract the model and import it directly.");
        return reinterpret_cast<F>(address);
    }

    using Action = int (*)(archive*);
    using Open = int (*)(archive*, const void*, std::size_t);
    using Next = int (*)(archive*, archive_entry**);
    using Read = std::ptrdiff_t (*)(archive*, void*, std::size_t);
    using Text = const char* (*)(archive_entry*);
    using WideText = const wchar_t* (*)(archive_entry*);
    using Size = std::int64_t (*)(archive_entry*);
    using Flag = int (*)(archive_entry*);
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    using Mode = unsigned short (*)(archive_entry*);
#else
    using Mode = unsigned int (*)(archive_entry*);
#endif

    const Action release = Symbol<Action>("archive_read_free");
    std::unique_ptr<archive, Action> handle{Symbol<archive* (*)()>("archive_read_new")(), release};
    const Next next = Symbol<Next>("archive_read_next_header");
    const Read read = Symbol<Read>("archive_read_data");
    const Size size = Symbol<Size>("archive_entry_size");
    const Flag sizeSet = Symbol<Flag>("archive_entry_size_is_set");
    const Mode type = Symbol<Mode>("archive_entry_filetype");
    const Flag encrypted = Symbol<Flag>("archive_entry_is_encrypted");
    const Text hardlink = Symbol<Text>("archive_entry_hardlink");
    const Text symlink = Symbol<Text>("archive_entry_symlink");
    const Text utf8 = Symbol<Text>("archive_entry_pathname_utf8");
    const WideText wide = Symbol<WideText>("archive_entry_pathname_w");
    archive_entry* entry = nullptr;

public:
    explicit Reader(const ModelArchive& input)
    {
        if (!handle) throw std::runtime_error("Could not start the archive reader.");
        auto* reader = handle.get();
        if (input.rar)
        {
            const bool v5 = input.bytes.startsWith(QByteArray("Rar!\x1a\x07\x01\x00", 8));
            if (Symbol<Action>(v5 ? "archive_read_support_format_rar5" :
                                    "archive_read_support_format_rar")(reader) != 0)
                throw std::runtime_error("This RAR version is unavailable on this system.");
        }
        else if (Symbol<Action>("archive_read_support_format_zip_seekable")(reader) != 0)
            throw std::runtime_error("ZIP support is unavailable on this system.");
        if (Symbol<Open>("archive_read_open_memory")(reader, input.bytes.constData(),
                                                     static_cast<std::size_t>(input.bytes.size())) != 0)
            throw std::runtime_error("Cannot open the archive. Choose a complete ZIP or RAR file.");
    }

    bool Advance()
    {
        const int status = next(handle.get(), &entry);
        if (status == 1) return false; // ARCHIVE_EOF
        if (status != 0 || !entry)
            throw std::runtime_error("The archive is damaged, encrypted or uses an unsupported format.");
        if (encrypted(entry)) throw std::runtime_error("Password-protected archives are not supported.");
        return true;
    }

    bool Regular() const
    {
        return type(entry) == 0100000 && !hardlink(entry) && !symlink(entry);
    }

    qint64 Length() const { return sizeSet(entry) ? size(entry) : -1; }

    QString Path() const
    {
        QString path;
        if (const auto* name = utf8(entry)) path = QString::fromUtf8(name);
        else if (const auto* wideName = wide(entry)) path = QString::fromWCharArray(wideName);
        if (path.size() > 1024) throw std::runtime_error("An archive path is too long.");
        path.replace('\\', '/');
        while (path.startsWith("./")) path.remove(0, 2);
        if (path.isEmpty() || path.startsWith('/') || path.contains(':') ||
            path.contains(QChar::ReplacementCharacter))
            throw std::runtime_error("The archive contains an invalid file name.");
        for (const auto ch : path)
            if (ch.category() == QChar::Other_Control || ch.category() == QChar::Other_Format)
                throw std::runtime_error("The archive contains an invalid file name.");
        for (const auto& part : path.split('/'))
            if (part.isEmpty() || part == "." || part == ".." || part.size() > 255)
                throw std::runtime_error("The archive contains an unsafe path.");
        return path;
    }

    std::vector<std::uint8_t> Bytes(std::size_t count)
    {
        if (!count || count > kModelLimit) throw std::runtime_error("Invalid model size.");
        std::vector<std::uint8_t> data(count);
        std::size_t offset = 0;
        while (offset < count)
        {
            const auto n = read(handle.get(), data.data() + offset, count - offset);
            if (n <= 0) throw std::runtime_error("The archived model is incomplete or cannot be decompressed.");
            offset += static_cast<std::size_t>(n);
        }
        // Read through EOF so a CRC failure or an incorrect declared size rejects the model.
        std::uint8_t extra{};
        if (read(handle.get(), &extra, 1) != 0)
            throw std::runtime_error("The archived model failed its size or integrity check.");
        return data;
    }
};

std::shared_ptr<ModelArchive> Scan(const QString& file)
{
    QFile stream(file);
    if (!QFileInfo(file).isFile() || !stream.open(QIODevice::ReadOnly))
        throw std::runtime_error("Cannot read the archive. Check that the download is complete.");
    const auto length = stream.size();
    if (length <= 0 || length > kArchiveLimit)
        throw std::runtime_error("Choose a non-empty archive up to 128 MiB.");
    auto result = std::make_shared<ModelArchive>();
    result->rar = file.endsWith(kRar, Qt::CaseInsensitive);
    result->bytes = stream.read(length + 1);
    if (result->bytes.size() != length || !stream.atEnd() || stream.error() != QFileDevice::NoError)
        throw std::runtime_error("The archive changed during import. Try again.");

    Reader reader(*result);
    QSet<QString> seen;
    qint64 remaining = 512 * kMiB;
    bool oversized = false;
    for (int ordinal = 0; reader.Advance(); ++ordinal)
    {
        if (ordinal >= kEntryLimit) throw std::runtime_error("Choose an archive with at most 4096 entries.");
        if (!reader.Regular()) continue;
        const auto size = reader.Length();
        if (size < 0 || size > remaining)
            throw std::runtime_error("The archive must declare its file sizes and expand to at most 512 MiB.");
        remaining -= size;
        const auto path = reader.Path();
        const auto leaf = path.section('/', -1);
        if (path.startsWith("__MACOSX/") || leaf.startsWith("._") ||
            !ModelFormatForFile(leaf.toStdString())) continue;
        if (!size || size > kModelLimit) { oversized = true; continue; }
        const auto key = path.normalized(QString::NormalizationForm_C).toCaseFolded();
        if (seen.contains(key)) throw std::runtime_error("The archive contains duplicate model paths.");
        seen.insert(key);
        if (result->models.size() >= kModelCountLimit)
            throw std::runtime_error("Choose an archive with at most 512 models.");
        result->models.push_back({path, ordinal, static_cast<std::size_t>(size)});
    }
    if (result->models.empty())
        throw std::runtime_error(oversized ? "Choose a non-empty model up to 32 MiB inside the archive." :
                                             "No supported 3D models were found in this archive.");
    std::sort(result->models.begin(), result->models.end(), [](const ArchivedModel& a, const ArchivedModel& b)
    { return a.path.compare(b.path, Qt::CaseInsensitive) < 0; });
    return result;
}
} // namespace

bool IsModelArchive(const QString& file)
{
    return file.endsWith(kZip, Qt::CaseInsensitive) || file.endsWith(kRar, Qt::CaseInsensitive);
}

QStringList ModelImportFilters()
{
    const auto patterns = [](const QString& extension)
    {
        return QStringLiteral("*%1 *%2").arg(extension, extension.toUpper());
    };
    const auto archives = patterns(kZip) + ' ' + patterns(kRar);
    QStringList models;
    QStringList filters;
    for (const auto& format : kModelFormats)
    {
        const auto mask = patterns(QString::fromLatin1(format.extension));
        const auto label = QString::fromLatin1(format.label);
        models << mask;
        const auto caption = format.content == ModelContent::GeometryOnly
            ? QCoreApplication::translate("ModelImport", "%1 geometry only (%2)")
            : QCoreApplication::translate("ModelImport", "%1 models (%2)");
        filters << caption.arg(label, mask);
    }
    models << archives;
    filters.prepend(QCoreApplication::translate("ModelImport", "Model archives (%1)").arg(archives));
    filters.prepend(QCoreApplication::translate("ModelImport", "Models and archives (%1)").arg(models.join(' ')));
    return filters;
}

ModelImportResult ReadArchivedModel(const ModelArchive& input, int index, const ModelSurfaceProgress& progress)
{
    ModelImportResult result;
    try
    {
        const auto& model = input.models.at(static_cast<std::size_t>(index));
        Reader reader(input);
        for (int i = 0; i <= model.ordinal; ++i)
            if (!reader.Advance()) throw std::runtime_error("The selected model was not found.");
        if (!reader.Regular() || reader.Path() != model.path || reader.Length() != static_cast<qint64>(model.size))
            throw std::runtime_error("The selected archive entry is invalid.");
        const auto leaf = model.path.section('/', -1);
        result.part = ImportModelPartBytes(std::filesystem::path(leaf.toStdU16String()), reader.Bytes(model.size),
                                           DecodeModelTexture, result.problem, progress, &result.omissions);
    }
    catch (const std::runtime_error& error) { result.problem = error.what(); }
    catch (const std::exception&) { result.problem = "Could not read the selected model."; }
    return result;
}

ModelImportResult PrepareModelImport(const QString& file, const ModelSurfaceProgress& progress)
{
    ModelImportResult result;
    try
    {
        if (IsModelArchive(file))
        {
            auto archive = Scan(file);
            if (archive->models.size() == 1) return ReadArchivedModel(*archive, 0, progress);
            result.choices = std::move(archive);
        }
        else result.part = ImportLocalModelPart(QFileInfo(file).filesystemFilePath(), DecodeModelTexture,
                                                result.problem, progress, &result.omissions);
    }
    catch (const std::runtime_error& error) { result.problem = error.what(); }
    catch (const std::exception&) { result.problem = "Could not read this model."; }
    return result;
}
} // namespace SagaEditor
