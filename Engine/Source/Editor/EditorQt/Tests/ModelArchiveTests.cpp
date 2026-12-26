// SPDX-License-Identifier: MPL-2.0

#include "SagaEditorQt/Panels/ModelArchive.h"
#include "ModelArchiveFixtures.h"

#include <gtest/gtest.h>
#include <QFile>
#include <QTemporaryDir>

namespace
{
// A triangle exported to Models/Boat.obj, deflated ZIP. No external tools
// are needed to run these tests on a clean machine.
QByteArray Boat()
{
    return QByteArray::fromBase64(
        "UEsDBBQAAAAIAAAAIQBD+W4qGAAAACAAAAAPAAAATW9kZWxzL0JvYXQub2JqK1MwAEGuMgVDKG0AYnGlKRgqGCkYcwEA"
        "UEsBAhQAFAAAAAgAAAAhAEP5bioYAAAAIAAAAA8AAAAAAAAAAAAAAIABAAAAAE1vZGVscy9Cb2F0Lm9ialBLBQYAAAAAAQABAD0AAABFAAAAAAA=");
}

void Save(const QString& name, const QByteArray& bytes)
{
    QFile file(name);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    ASSERT_EQ(file.write(bytes), bytes.size());
}

TEST(ModelArchiveTests, CompressedZipAndRarUseTheSameSourceAsLooseFiles)
{
    QTemporaryDir root;
    ASSERT_TRUE(root.isValid());
    const auto zip = root.filePath("Ship.ZIP");
    const auto rar = root.filePath("Wings.rar");
    const auto local = root.filePath("Renamed.ObJ");
    const QByteArray triangle("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    Save(zip, Boat());
    Save(rar, SagaEditor::TestArchives::Plane());
    for (const auto& file : {zip, rar})
    {
        const auto result = SagaEditor::PrepareModelImport(file);
        ASSERT_TRUE(result.part) << result.problem;
        EXPECT_FALSE(result.choices);
        EXPECT_EQ(result.part->displayName, file == zip ? "Boat" : "Plane");
        Save(local, file == zip ? triangle : QByteArray("# low poly test model\n").repeated(80) + triangle);
        const auto loose = SagaEditor::PrepareModelImport(local);
        ASSERT_TRUE(loose.part) << loose.problem;
        if (file == zip)
            EXPECT_EQ(result.part->models.at(0).id, "obj.697b00ab13410c52a542d2e9c63711fc");
        EXPECT_EQ(result.part->models.at(0).assetJson, loose.part->models.at(0).assetJson);
    }
    EXPECT_FALSE(QFile::exists(root.filePath("Models")));
}

TEST(ModelArchiveTests, RejectsUnsupportedNamesEvenWithValidGeometry)
{
    QTemporaryDir root;
    ASSERT_TRUE(root.isValid());
    const QByteArray triangle("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    for (const auto* file : {"Boat.fbx", "Boat.obj.bak", "Boat.png", "Boat"})
    {
        const auto path = root.filePath(file);
        Save(path, triangle);
        const auto result = SagaEditor::PrepareModelImport(path);
        EXPECT_FALSE(result.part || result.choices);
        EXPECT_FALSE(result.problem.empty());
    }
    const auto archive = root.filePath("Boat.ZiP");
    Save(archive, Boat().replace("Boat.obj", "Boat.ObJ"));
    const auto supported = SagaEditor::PrepareModelImport(archive);
    ASSERT_TRUE(supported.part) << supported.problem;
    EXPECT_EQ(supported.part->models.front().id, "obj.697b00ab13410c52a542d2e9c63711fc");
}

TEST(ModelArchiveTests, Utf8NamesArePreserved)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto path = dir.filePath("Names.zip");
    Save(path, QByteArray::fromBase64(
        "UEsDBBQAAAgIAAAAIQBD+W4qGAAAACAAAAARAAAATWF2aS/EsMWfYXJldC5PQkorUzAAQa4yBUMobQBicaUpGCoYKRhzAQB"
        "QSwECFAAUAAAICAAAACEAQ/luKhgAAAAgAAAAEQAAAAAAAAAAAAAAgAEAAAAATWF2aS/EsMWfYXJldC5PQkpQSwUGAAAAAAEAAQA/AAAARwAAAAAA"));
    const auto result = SagaEditor::PrepareModelImport(path);
    ASSERT_TRUE(result.part) << result.problem;
    EXPECT_EQ(result.part->displayName, "İşaret");
}

TEST(ModelArchiveTests, BrokenUnsafeUnsupportedOrOversizedArchivesNeverProduceParts)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto path = dir.filePath("Boat.zip");
    auto damaged = Boat();
    damaged[47] = static_cast<char>(damaged.at(47) ^ 4);
    auto duplicate = SagaEditor::TestArchives::TwoBoats();
    duplicate.replace("B/Boat.OBJ", "a/Boat.OBJ");
    for (const auto& bytes : {Boat().left(48), damaged, duplicate, QByteArray("broken"), QByteArray{},
                              Boat().replace("Models/", "../bad/"), Boat().replace("Models/", "/local/"),
                              Boat().replace("Boat.obj", "Boat.fbx"), Boat().replace("Boat.obj", "Boat.zip")})
    {
        Save(path, bytes);
        const auto result = SagaEditor::PrepareModelImport(path);
        EXPECT_FALSE(result.part);
        EXPECT_FALSE(result.choices);
        EXPECT_FALSE(result.problem.empty());
    }
    ASSERT_TRUE(QFile::resize(path, 128 * 1024 * 1024 + 1));
    const auto result = SagaEditor::PrepareModelImport(path);
    EXPECT_FALSE(result.part);
    EXPECT_NE(result.problem.find("128 MiB"), std::string::npos);
}
} // namespace
