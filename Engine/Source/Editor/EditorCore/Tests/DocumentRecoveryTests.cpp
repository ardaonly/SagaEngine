// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Documents/TextDocument.h"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <functional>
#include <memory>

#ifdef _WIN32
#include <windows.h>
// Keep the common dialog macro from rewriting TextDocument::ReplaceText.
#ifdef ReplaceText
#undef ReplaceText
#endif
#endif

namespace
{
namespace fs = std::filesystem;

fs::path Root(std::string_view name)
{
    const auto root = fs::temp_directory_path() / ("saga-recovery-" + std::string(name) + "-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "Scripts");
    std::ofstream(root / "Fixture.sagaproj", std::ios::binary) << "{}\n";
    std::ofstream(root / "Scripts/Door.cs", std::ios::binary) << "original\n";
    return root;
}

std::string Read(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// Arm only around Save(). ReplaceText can write a journal through the same
// publisher, and the document may have normalized the caller's source path.
struct SaveFault
{
    using Point = SagaEditor::DocumentPersistenceFaultPoint;

    explicit SaveFault(Point selected) : target(selected) {}

    std::error_code operator()(Point current, const fs::path& path)
    {
        if (!armed) return {};
        if (current == Point::TemporaryOpen) temporary = path;
        if (current != target) return {};
        ++hits;
        observed = path;
        return std::make_error_code(std::errc::io_error);
    }

    SagaEditor::DocumentSaveStatus DuringSave(SagaEditor::TextDocument& document)
    {
        armed = true;
        const auto status = document.Save();
        armed = false;
        return status;
    }

    Point target;
    bool armed = false;
    int hits = 0;
    fs::path observed;
    fs::path temporary;
};
}

TEST(DocumentRecoveryTests, IndependentPublishersDoNotShareTemporaryNames)
{
    using Point = SagaEditor::DocumentPersistenceFaultPoint;
    const auto root = Root("nested");
    const auto source = root / "Scripts/Door.cs";
    fs::path first;
    fs::path second;
    SagaEditor::AtomicDocumentPersistence inner([&](Point point, const fs::path& path)
    {
        if (point == Point::TemporaryOpen) second = path;
        return std::error_code{};
    });
    SagaEditor::AtomicDocumentPersistence outer([&](Point point, const fs::path& path)
    {
        if (point == Point::TemporaryWrite)
        {
            first = path;
            EXPECT_TRUE(inner.Publish(source, "nested\n", "1").renamed);
        }
        return std::error_code{};
    });
    EXPECT_TRUE(outer.Publish(source, "outer\n", "1").renamed);
    EXPECT_FALSE(first.empty());
    EXPECT_FALSE(second.empty());
    EXPECT_NE(first, second);
    EXPECT_EQ(Read(source), "outer\n");
    fs::remove_all(root);
}

TEST(DocumentRecoveryTests, HistoryEvictsOldEntriesAndBranchesAfterUndo)
{
    const auto root = Root("history");
    SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Scripts/Door.cs", 1, true);
    ASSERT_TRUE(document.Load());
    for (int edit = 1; edit <= 1030; ++edit)
        ASSERT_TRUE(document.ReplaceText(std::to_string(edit)));
    while (document.CanUndo()) ASSERT_TRUE(document.Undo());
    EXPECT_EQ(document.Text(), "7");
    ASSERT_TRUE(document.Redo());
    EXPECT_EQ(document.Text(), "8");
    ASSERT_TRUE(document.ReplaceText("branched"));
    EXPECT_FALSE(document.CanRedo());
    ASSERT_TRUE(document.DiscardRecovery());
    fs::remove_all(root);
}

TEST(DocumentRecoveryTests, RetriesFailedWritesAndDirectorySyncWithoutAnotherEdit)
{
    using Point = SagaEditor::DocumentPersistenceFaultPoint;
    for (const auto fault : {Point::TemporaryWrite, Point::ParentDirectorySync})
    {
        const auto root = Root("retry");
        bool fail = true;
        auto persistence = std::make_shared<SagaEditor::AtomicDocumentPersistence>(
            [&](Point point, const fs::path&)
            {
                return fail && point == fault ? std::make_error_code(std::errc::io_error)
                                             : std::error_code{};
            });
        SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
            root / "Scripts/Door.cs", 1, true, {}, persistence);
        ASSERT_TRUE(document.Load());
        ASSERT_TRUE(document.ReplaceText("pending\n"));
        EXPECT_TRUE(document.HasPendingRecovery());
        EXPECT_EQ(document.InspectRecovery(), SagaEditor::DocumentRecoveryStatus::IoFailure);
        EXPECT_FALSE(document.Reload());
        EXPECT_EQ(document.Text(), "pending\n");
        fail = false;
        document.FlushRecovery();
        EXPECT_FALSE(document.HasPendingRecovery());
        EXPECT_TRUE(document.Recovery().diagnostic.code.empty());
        EXPECT_EQ(document.InspectRecovery(), SagaEditor::DocumentRecoveryStatus::Recoverable);
        EXPECT_EQ(document.Recovery().recoverableText, "pending\n");
        fs::remove_all(root);
    }
}

TEST(DocumentRecoveryTests, FailedJournalRemovalOnUndoStaysVisibleUntilRetry)
{
    using Point = SagaEditor::DocumentPersistenceFaultPoint;
    const auto root = Root("undo-retry");
    bool fail = true;
    auto persistence = std::make_shared<SagaEditor::AtomicDocumentPersistence>(
        [&](Point point, const fs::path&)
        {
            return fail && point == Point::RecoveryCleanup ? std::make_error_code(std::errc::io_error)
                                                           : std::error_code{};
        });
    SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Scripts/Door.cs", 1, true, {}, persistence);
    ASSERT_TRUE(document.Load());
    ASSERT_TRUE(document.ReplaceText("pending\n"));
    ASSERT_TRUE(document.Undo());
    EXPECT_TRUE(document.HasPendingRecovery());
    EXPECT_EQ(document.Recovery().diagnostic.code, "Document.RecoveryDiscardFailed");
    fail = false;
    document.FlushRecovery();
    EXPECT_FALSE(document.HasPendingRecovery());
    EXPECT_FALSE(fs::exists(document.Snapshot().recoveryReference));
    EXPECT_EQ(document.Recovery().status, SagaEditor::DocumentRecoveryStatus::None);
    fs::remove_all(root);
}

#ifndef _WIN32
TEST(DocumentRecoveryTests, AtomicSavePreservesExistingAccessBits)
{
    const auto root = Root("mode");
    const auto path = root / "Scripts/Door.cs";
    const auto bits = fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read;
    fs::permissions(path, bits);
    SagaEditor::AtomicDocumentPersistence persistence;
    const auto result = persistence.Publish(path, "changed\n", "1");
    ASSERT_TRUE(result.renamed);
    EXPECT_FALSE(result.error);
    EXPECT_EQ(fs::status(path).permissions() & fs::perms::mask, bits);
    fs::remove_all(root);
}
#endif

TEST(DocumentRecoveryTests, RestartOffersExactBaseRecoveryWithoutAutomaticOverwrite)
{
    const auto root = Root("restart");
    {
        SagaEditor::TextDocument first("door", SagaEditor::DocumentKind::CSharpSource,
            root / "Scripts/Door.cs", 1, true);
        ASSERT_TRUE(first.Load());
        ASSERT_TRUE(first.ReplaceText("recover me\n"));
        EXPECT_TRUE(fs::is_regular_file(first.Snapshot().recoveryReference));
    }
    SagaEditor::TextDocument restarted("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Scripts/Door.cs", 1, true);
    ASSERT_TRUE(restarted.Load());
    EXPECT_EQ(restarted.Text(), "original\n");
    EXPECT_EQ(restarted.Recovery().status, SagaEditor::DocumentRecoveryStatus::Recoverable);
    ASSERT_TRUE(restarted.RecoverAsDirtyBuffer());
    EXPECT_EQ(restarted.Text(), "recover me\n");
    EXPECT_TRUE(restarted.Snapshot().dirty);
    fs::remove_all(root);
}

TEST(DocumentRecoveryTests, DiskChangesDuringThePromptLeaveBothVersionsAlone)
{
    for (const bool removeSource : {false, true})
    {
        const auto root = Root("prompt-disk");
        const auto path = root / "Scripts/Door.cs";
        SagaEditor::TextDocument writer("door", SagaEditor::DocumentKind::CSharpSource, path, 1, true);
        ASSERT_TRUE(writer.Load());
        ASSERT_TRUE(writer.ReplaceText("candidate\n"));
        const auto copy = writer.Snapshot().recoveryReference;
        const auto before = Read(copy);
        SagaEditor::TextDocument reader("door", SagaEditor::DocumentKind::CSharpSource, path, 1, true);
        ASSERT_TRUE(reader.Load());
        ASSERT_EQ(reader.Recovery().status, SagaEditor::DocumentRecoveryStatus::Recoverable);
        if (removeSource)
            fs::remove(path);
        else
            std::ofstream(path, std::ios::binary) << "external\n";

        EXPECT_FALSE(reader.RecoverAsDirtyBuffer());
        EXPECT_EQ(reader.Recovery().status, SagaEditor::DocumentRecoveryStatus::StaleBase);
        EXPECT_FALSE(reader.Snapshot().dirty);
        EXPECT_EQ(reader.Text(), "original\n");
        EXPECT_EQ(Read(copy), before);
        if (removeSource)
            EXPECT_FALSE(fs::exists(path));
        else
            EXPECT_EQ(Read(path), "external\n");
        fs::remove_all(root);
    }
}

TEST(DocumentRecoveryTests, ReplacedCopyRequiresANewDecisionForRecoverAndDiscard)
{
    const auto root = Root("prompt-copy");
    const auto path = root / "Scripts/Door.cs";
    SagaEditor::TextDocument writer("door", SagaEditor::DocumentKind::CSharpSource, path, 1, true);
    ASSERT_TRUE(writer.Load());
    ASSERT_TRUE(writer.ReplaceText("first\n"));
    SagaEditor::TextDocument reader("door", SagaEditor::DocumentKind::CSharpSource, path, 1, true);
    SagaEditor::TextDocument other("door", SagaEditor::DocumentKind::CSharpSource, path, 1, true);
    ASSERT_TRUE(reader.Load());
    ASSERT_TRUE(other.Load());
    ASSERT_TRUE(writer.ReplaceText("second\n"));
    writer.FlushRecovery();
    const auto copy = writer.Snapshot().recoveryReference;
    const auto before = Read(copy);
    EXPECT_FALSE(reader.RecoverAsDirtyBuffer());
    EXPECT_FALSE(other.DiscardOfferedRecovery());
    EXPECT_EQ(Read(copy), before);
    EXPECT_EQ(Read(path), "original\n");
    EXPECT_EQ(reader.Text(), "original\n");
    ASSERT_TRUE(reader.Load());
    ASSERT_TRUE(reader.RecoverAsDirtyBuffer());
    EXPECT_EQ(reader.Text(), "second\n");
    EXPECT_FALSE(reader.DiscardOfferedRecovery());
    EXPECT_TRUE(fs::exists(copy));
    fs::remove_all(root);
}

TEST(DocumentRecoveryTests, ExternalEditMakesCandidateStaleAndNeverAutoApplies)
{
    const auto root = Root("external");
    {
        SagaEditor::TextDocument first("door", SagaEditor::DocumentKind::CSharpSource,
            root / "Scripts/Door.cs", 1, true);
        ASSERT_TRUE(first.Load());
        ASSERT_TRUE(first.ReplaceText("candidate\n"));
    }
    std::ofstream(root / "Scripts/Door.cs", std::ios::binary) << "external\n";
    SagaEditor::TextDocument restarted("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Scripts/Door.cs", 1, true);
    ASSERT_TRUE(restarted.Load());
    EXPECT_EQ(restarted.Text(), "external\n");
    EXPECT_EQ(restarted.Recovery().status, SagaEditor::DocumentRecoveryStatus::StaleBase);
    EXPECT_FALSE(restarted.RecoverAsDirtyBuffer());
    EXPECT_EQ(restarted.Text(), "external\n");
    fs::remove_all(root);
}

TEST(DocumentRecoveryTests, PreRenameFaultsPreserveCanonicalBytes)
{
    using Point = SagaEditor::DocumentPersistenceFaultPoint;
    for (const auto point : {Point::TemporaryOpen, Point::TemporaryWrite,
            Point::TemporaryFlush, Point::FileSync, Point::AtomicRename})
    {
        SCOPED_TRACE(::testing::Message() << "Publication fault " << static_cast<int>(point));
        const auto root = Root("fault");
        SaveFault fault(point);
        auto persistence = std::make_shared<SagaEditor::AtomicDocumentPersistence>(std::ref(fault));
        // Exercise a path that normalizes differently even without a Windows short name.
        const auto alias = root / "Scripts" / "." / "Door.cs";
        SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
            alias, 1, true, {}, persistence);
        ASSERT_TRUE(document.Load());
        ASSERT_TRUE(document.ReplaceText("replacement\n"));
        document.FlushRecovery();
        ASSERT_FALSE(document.HasPendingRecovery());
        const auto before = document.Snapshot();
        ASSERT_TRUE(fs::equivalent(alias, before.canonicalSourcePath));
        const auto journal = Read(before.recoveryReference);
        ASSERT_FALSE(journal.empty());

        const auto status = fault.DuringSave(document);
        ASSERT_EQ(fault.hits, 1);
        ASSERT_FALSE(fault.temporary.empty());
        EXPECT_EQ(fault.observed, point == Point::AtomicRename ? before.canonicalSourcePath : fault.temporary);
        EXPECT_FALSE(fs::exists(fault.temporary));
        EXPECT_EQ(status, SagaEditor::DocumentSaveStatus::WriteFailed);
        EXPECT_EQ(Read(before.canonicalSourcePath), "original\n");
        EXPECT_EQ(Read(before.recoveryReference), journal);
        EXPECT_EQ(document.Text(), "replacement\n");
        EXPECT_EQ(document.Snapshot().baseDiskHash, before.baseDiskHash);
        EXPECT_EQ(document.Snapshot().inMemoryRevision, before.inMemoryRevision);
        EXPECT_TRUE(document.Snapshot().dirty);
        EXPECT_TRUE(document.CanUndo());
        EXPECT_EQ(document.RequestClose(), SagaEditor::DocumentCloseStatus::RequiresDecision);
        ASSERT_FALSE(document.Diagnostics().empty());
        EXPECT_EQ(document.Diagnostics().front().code, "Document.AtomicSaveFailed");

        ASSERT_EQ(document.Save(), SagaEditor::DocumentSaveStatus::Saved);
        EXPECT_EQ(Read(before.canonicalSourcePath), "replacement\n");
        EXPECT_FALSE(fs::exists(before.recoveryReference));
        EXPECT_FALSE(document.Snapshot().dirty);
        EXPECT_TRUE(document.Diagnostics().empty());
        fs::remove_all(root);
    }
}

TEST(DocumentRecoveryTests, PostRenameSyncAndRecoveryCleanupFaultsKeepNewCanonicalFileValid)
{
    using Point = SagaEditor::DocumentPersistenceFaultPoint;
    for (const auto point : {Point::ParentDirectorySync, Point::RecoveryCleanup})
    {
        SCOPED_TRACE(::testing::Message() << "Publication fault " << static_cast<int>(point));
        const auto root = Root("post-rename");
        SaveFault fault(point);
        auto persistence = std::make_shared<SagaEditor::AtomicDocumentPersistence>(std::ref(fault));
        SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
            root / "Scripts/Door.cs", 1, true, {}, persistence);
        ASSERT_TRUE(document.Load());
        ASSERT_TRUE(document.ReplaceText("replacement\n"));
        document.FlushRecovery();
        ASSERT_FALSE(document.HasPendingRecovery());
        const auto& snapshot = document.Snapshot();
        ASSERT_TRUE(fs::is_regular_file(snapshot.recoveryReference));

        const auto status = fault.DuringSave(document);
        ASSERT_EQ(fault.hits, 1);
        const bool cleanup = point == Point::RecoveryCleanup;
        const auto target = cleanup ? snapshot.recoveryReference : snapshot.canonicalSourcePath.parent_path();
        EXPECT_EQ(fault.observed, target);
        EXPECT_EQ(status, SagaEditor::DocumentSaveStatus::Saved);
        EXPECT_EQ(Read(snapshot.canonicalSourcePath), "replacement\n");
        EXPECT_FALSE(snapshot.dirty);
        ASSERT_EQ(document.Diagnostics().size(), 1u);
        EXPECT_EQ(document.Diagnostics().front().code,
                  cleanup ? "Document.RecoveryCleanupDeferred" : "Document.PostRenameDurabilityWarning");
        EXPECT_EQ(document.HasPendingRecovery(), cleanup);
        EXPECT_EQ(fs::exists(snapshot.recoveryReference), cleanup);
        document.FlushRecovery();
        EXPECT_FALSE(document.HasPendingRecovery());
        EXPECT_FALSE(fs::exists(snapshot.recoveryReference));
        EXPECT_EQ(Read(snapshot.canonicalSourcePath), "replacement\n");
        fs::remove_all(root);
    }
}

TEST(DocumentRecoveryTests, FailedSaveRetriesThePendingJournalBeforeReturning)
{
    using Point = SagaEditor::DocumentPersistenceFaultPoint;
    for (const bool failJournalAgain : {false, true})
    {
        SCOPED_TRACE(::testing::Message() << "Journal also fails " << failJournalAgain);
        const auto root = Root("pending-save");
        fs::path journal;
        bool blockJournal = false;
        bool blockSource = false;
        int journalAttempts = 0;
        auto persistence = std::make_shared<SagaEditor::AtomicDocumentPersistence>(
            [&](Point point, const fs::path& path) -> std::error_code
            {
                if (point != Point::AtomicRename) return {};
                const bool recovery = path == journal;
                if (recovery) ++journalAttempts;
                if (recovery ? blockJournal : blockSource)
                    return std::make_error_code(std::errc::io_error);
                return {};
            });
        const auto source = root / "Scripts/Door.cs";
        SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
            source, 1, true, {}, persistence);
        ASSERT_TRUE(document.Load());
        journal = document.Snapshot().recoveryReference;
        ASSERT_TRUE(document.ReplaceText("first\n"));
        document.FlushRecovery();
        const auto previous = Read(journal);
        ASSERT_FALSE(previous.empty());

        // Leave the latest edit pending even on machines slower than the typing interval.
        blockJournal = true;
        ASSERT_TRUE(document.ReplaceText("latest\n"));
        ASSERT_TRUE(document.HasPendingRecovery());
        blockJournal = failJournalAgain;
        blockSource = true;
        journalAttempts = 0;
        ASSERT_EQ(document.Save(), SagaEditor::DocumentSaveStatus::WriteFailed);
        EXPECT_EQ(journalAttempts, 1);
        EXPECT_EQ(Read(source), "original\n");
        EXPECT_EQ(document.Text(), "latest\n");
        EXPECT_TRUE(document.Snapshot().dirty);
        EXPECT_EQ(document.HasPendingRecovery(), failJournalAgain);
        ASSERT_FALSE(document.Diagnostics().empty());
        EXPECT_EQ(document.Diagnostics().front().code, "Document.AtomicSaveFailed");
        if (failJournalAgain)
        {
            EXPECT_EQ(Read(journal), previous);
            EXPECT_EQ(document.Recovery().status, SagaEditor::DocumentRecoveryStatus::IoFailure);
            EXPECT_EQ(document.Recovery().diagnostic.code, "Document.RecoveryPublishFailed");
            blockJournal = false;
            document.FlushRecovery();
        }
        EXPECT_FALSE(document.HasPendingRecovery());

        // A second reader sees the disk state without flushing the original document.
        SagaEditor::TextDocument reader("door", SagaEditor::DocumentKind::CSharpSource, source, 1, true);
        ASSERT_TRUE(reader.Load());
        EXPECT_EQ(reader.Text(), "original\n");
        EXPECT_EQ(reader.Recovery().status, SagaEditor::DocumentRecoveryStatus::Recoverable);
        EXPECT_EQ(reader.Recovery().recoverableText, "latest\n");
        blockSource = false;
        ASSERT_EQ(document.Save(), SagaEditor::DocumentSaveStatus::Saved);
        EXPECT_EQ(Read(source), "latest\n");
        EXPECT_FALSE(fs::exists(journal));
        fs::remove_all(root);
    }
}

TEST(DocumentRecoveryTests, SaveConflictKeepsLatestCandidateOnItsOriginalBase)
{
    using Point = SagaEditor::DocumentPersistenceFaultPoint;
    const auto root = Root("pending-conflict");
    const auto source = root / "Scripts/Door.cs";
    bool block = true;
    auto persistence = std::make_shared<SagaEditor::AtomicDocumentPersistence>(
        [&](Point point, const fs::path&)
        {
            return block && point == Point::TemporaryWrite ? std::make_error_code(std::errc::io_error)
                                                         : std::error_code{};
        });
    SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
        source, 1, true, {}, persistence);
    ASSERT_TRUE(document.Load());
    const auto base = document.Snapshot().baseDiskHash;
    ASSERT_TRUE(document.ReplaceText("local\n"));
    ASSERT_TRUE(document.HasPendingRecovery());
    block = false;
    std::ofstream(source, std::ios::binary | std::ios::trunc) << "external\n";
    ASSERT_EQ(document.Save(), SagaEditor::DocumentSaveStatus::Conflict);
    EXPECT_FALSE(document.HasPendingRecovery());
    EXPECT_EQ(document.Snapshot().baseDiskHash, base);
    EXPECT_EQ(document.Snapshot().externalChange, SagaEditor::DocumentExternalChangeState::Changed);
    EXPECT_TRUE(document.Snapshot().dirty);
    EXPECT_EQ(document.Text(), "local\n");

    SagaEditor::TextDocument reader("door", SagaEditor::DocumentKind::CSharpSource, source, 1, true);
    ASSERT_TRUE(reader.Load());
    EXPECT_EQ(reader.Recovery().status, SagaEditor::DocumentRecoveryStatus::StaleBase);
    EXPECT_EQ(reader.Recovery().baseDiskHash, base);
    EXPECT_EQ(reader.Recovery().recoverableText, "local\n");
    EXPECT_FALSE(reader.RecoverAsDirtyBuffer());
    EXPECT_EQ(reader.Text(), "external\n");
    EXPECT_EQ(Read(source), "external\n");
    fs::remove_all(root);
}

#ifdef _WIN32
TEST(DocumentRecoveryTests, WindowsSharingViolationLeavesTheDocumentReadyToRetry)
{
    const auto root = Root("sharing");
    const auto source = root / "Scripts/Door.cs";
    SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource, source, 1, true);
    ASSERT_TRUE(document.Load());
    ASSERT_TRUE(document.ReplaceText("pending\n"));
    document.FlushRecovery();
    const auto journal = document.Snapshot().recoveryReference;
    ASSERT_TRUE(fs::is_regular_file(journal));

    // Readers may still check the base, but the open handle denies replacement.
    const auto handle = ::CreateFileW(source.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ASSERT_NE(handle, INVALID_HANDLE_VALUE);
    const auto status = document.Save();
    ASSERT_TRUE(::CloseHandle(handle));
    ASSERT_EQ(status, SagaEditor::DocumentSaveStatus::WriteFailed);
    EXPECT_EQ(Read(source), "original\n");
    EXPECT_EQ(document.Text(), "pending\n");
    EXPECT_TRUE(document.Snapshot().dirty);
    EXPECT_EQ(document.InspectRecovery(), SagaEditor::DocumentRecoveryStatus::Recoverable);
    EXPECT_EQ(document.Recovery().recoverableText, "pending\n");

    ASSERT_EQ(document.Save(), SagaEditor::DocumentSaveStatus::Saved);
    EXPECT_EQ(Read(source), "pending\n");
    EXPECT_FALSE(document.Snapshot().dirty);
    EXPECT_FALSE(fs::exists(journal));
    fs::remove_all(root);
}
#endif

TEST(DocumentRecoveryTests, SuccessfulSaveRemovesObsoleteJournal)
{
    const auto root = Root("cleanup");
    SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Scripts/Door.cs", 1, true);
    ASSERT_TRUE(document.Load());
    ASSERT_TRUE(document.ReplaceText("saved\n"));
    const auto journal = document.Snapshot().recoveryReference;
    ASSERT_TRUE(fs::exists(journal));
    ASSERT_EQ(document.Save(), SagaEditor::DocumentSaveStatus::Saved);
    EXPECT_FALSE(fs::exists(journal));
    fs::remove_all(root);
}

TEST(DocumentRecoveryTests, InvalidJournalIsTypedAndCanBeDiscarded)
{
    const auto root = Root("invalid");
    fs::path journal;
    {
        SagaEditor::TextDocument first("door", SagaEditor::DocumentKind::CSharpSource,
            root / "Scripts/Door.cs", 1, true);
        ASSERT_TRUE(first.Load());
        ASSERT_TRUE(first.ReplaceText("candidate\n"));
        journal = first.Snapshot().recoveryReference;
    }
    std::ofstream(journal, std::ios::binary | std::ios::trunc) << "not json\n";
    SagaEditor::TextDocument restarted("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Scripts/Door.cs", 1, true);
    ASSERT_TRUE(restarted.Load());
    EXPECT_EQ(restarted.Recovery().status, SagaEditor::DocumentRecoveryStatus::Invalid);
    EXPECT_EQ(restarted.Recovery().diagnostic.code, "Document.RecoveryInvalid");
    EXPECT_TRUE(restarted.DiscardRecovery());
    EXPECT_FALSE(fs::exists(journal));
    fs::remove_all(root);
}

TEST(DocumentRecoveryTests, CandidateAlreadyOnDiskIsTypedObsolete)
{
    const auto root = Root("obsolete");
    {
        SagaEditor::TextDocument first("door", SagaEditor::DocumentKind::CSharpSource,
            root / "Scripts/Door.cs", 1, true);
        ASSERT_TRUE(first.Load());
        ASSERT_TRUE(first.ReplaceText("already saved\n"));
    }
    std::ofstream(root / "Scripts/Door.cs", std::ios::binary | std::ios::trunc)
        << "already saved\n";
    SagaEditor::TextDocument restarted("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Scripts/Door.cs", 1, true);
    ASSERT_TRUE(restarted.Load());
    EXPECT_EQ(restarted.Recovery().status, SagaEditor::DocumentRecoveryStatus::Obsolete);
    EXPECT_EQ(restarted.Text(), "already saved\n");
    EXPECT_FALSE(restarted.Snapshot().dirty);
    fs::remove_all(root);
}

TEST(DocumentRecoveryTests, SameDocumentIdAtDifferentPathsUsesDistinctJournals)
{
    const auto root = Root("path-identity");
    fs::create_directories(root / "Other");
    std::ofstream(root / "Other/Door.cs", std::ios::binary) << "other\n";
    SagaEditor::TextDocument first("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Scripts/Door.cs", 1, true);
    SagaEditor::TextDocument second("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Other/Door.cs", 1, true);
    ASSERT_TRUE(first.Load());
    ASSERT_TRUE(second.Load());
    EXPECT_NE(first.Snapshot().recoveryReference, second.Snapshot().recoveryReference);
    ASSERT_TRUE(first.ReplaceText("first\n"));
    ASSERT_TRUE(second.ReplaceText("second\n"));
    EXPECT_TRUE(fs::is_regular_file(first.Snapshot().recoveryReference));
    EXPECT_TRUE(fs::is_regular_file(second.Snapshot().recoveryReference));
    fs::remove_all(root);
}

TEST(DocumentRecoveryTests, FastTypingWritesTheJournalOnceAndAPauseCatchesUp)
{
    const auto root = Root("typing");
    fs::path journal;
    {
        SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
            root / "Scripts/Door.cs", 1, true);
        ASSERT_TRUE(document.Load());
        journal = document.Snapshot().recoveryReference;
        ASSERT_TRUE(document.ReplaceText("a\n"));
        ASSERT_TRUE(fs::is_regular_file(journal));
        EXPECT_FALSE(document.HasPendingRecovery());
        const auto firstWrite = Read(journal);
        ASSERT_TRUE(document.ReplaceText("ab\n"));
        ASSERT_TRUE(document.ReplaceText("abc\n"));
        EXPECT_TRUE(document.HasPendingRecovery());
        EXPECT_EQ(Read(journal), firstWrite);
        document.FlushRecovery();
        EXPECT_FALSE(document.HasPendingRecovery());
        EXPECT_NE(Read(journal).find("abc"), std::string::npos);
        ASSERT_TRUE(document.ReplaceText("abcd\n"));
        EXPECT_TRUE(document.HasPendingRecovery());
    }
    SagaEditor::TextDocument restarted("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Scripts/Door.cs", 1, true);
    ASSERT_TRUE(restarted.Load());
    ASSERT_EQ(restarted.Recovery().status, SagaEditor::DocumentRecoveryStatus::Recoverable);
    EXPECT_EQ(restarted.Recovery().recoverableText, "abcd\n");
    fs::remove_all(root);
}

TEST(DocumentRecoveryTests, UndoToCleanAndSaveDropTheJournalEvenWhileTyping)
{
    const auto root = Root("typing-clean");
    SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
        root / "Scripts/Door.cs", 1, true);
    ASSERT_TRUE(document.Load());
    const auto journal = document.Snapshot().recoveryReference;
    ASSERT_TRUE(document.ReplaceText("x\n"));
    ASSERT_TRUE(fs::exists(journal));
    ASSERT_TRUE(document.Undo());
    EXPECT_FALSE(document.Snapshot().dirty);
    EXPECT_FALSE(fs::exists(journal));
    EXPECT_FALSE(document.HasPendingRecovery());
    ASSERT_TRUE(document.ReplaceText("y\n"));
    ASSERT_TRUE(document.ReplaceText("yz\n"));
    EXPECT_TRUE(document.HasPendingRecovery());
    ASSERT_EQ(document.Save(), SagaEditor::DocumentSaveStatus::Saved);
    EXPECT_FALSE(document.HasPendingRecovery());
    EXPECT_FALSE(fs::exists(journal));
    document.FlushRecovery();
    EXPECT_FALSE(fs::exists(journal));
    fs::remove_all(root);
}
