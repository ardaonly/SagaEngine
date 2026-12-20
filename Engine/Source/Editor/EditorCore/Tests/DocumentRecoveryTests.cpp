// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Documents/TextDocument.h"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>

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
        const auto root = Root("fault");
        auto persistence = std::make_shared<SagaEditor::AtomicDocumentPersistence>(
            [point, source = root / "Scripts/Door.cs"](Point current, const fs::path& path)
            {
                return current == point && (path == source || path.filename().string().find("Door.cs.saga-tmp") == 0)
                    ? std::make_error_code(std::errc::io_error) : std::error_code{};
            });
        SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
            root / "Scripts/Door.cs", 1, true, {}, persistence);
        ASSERT_TRUE(document.Load());
        ASSERT_TRUE(document.ReplaceText("replacement\n"));
        EXPECT_EQ(document.Save(), SagaEditor::DocumentSaveStatus::WriteFailed);
        EXPECT_EQ(Read(root / "Scripts/Door.cs"), "original\n");
        fs::remove_all(root);
    }
}

TEST(DocumentRecoveryTests, PostRenameSyncAndRecoveryCleanupFaultsKeepNewCanonicalFileValid)
{
    using Point = SagaEditor::DocumentPersistenceFaultPoint;
    for (const auto point : {Point::ParentDirectorySync, Point::RecoveryCleanup})
    {
        const auto root = Root("post-rename");
        auto persistence = std::make_shared<SagaEditor::AtomicDocumentPersistence>(
            [point, source = root / "Scripts/Door.cs"](Point current, const fs::path& path)
            {
                const auto applies = point == Point::ParentDirectorySync
                    ? path == source.parent_path() : path.extension() == ".json";
                return current == point && applies
                    ? std::make_error_code(std::errc::io_error) : std::error_code{};
            });
        SagaEditor::TextDocument document("door", SagaEditor::DocumentKind::CSharpSource,
            root / "Scripts/Door.cs", 1, true, {}, persistence);
        ASSERT_TRUE(document.Load());
        ASSERT_TRUE(document.ReplaceText("replacement\n"));
        EXPECT_EQ(document.Save(), SagaEditor::DocumentSaveStatus::Saved);
        EXPECT_EQ(Read(root / "Scripts/Door.cs"), "replacement\n");
        EXPECT_FALSE(document.Snapshot().dirty);
        fs::remove_all(root);
    }
}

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
