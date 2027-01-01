// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Kit/ProjectSounds.h"
#include "SagaEditor/Kit/KitItems.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>

namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;

std::string ReadText(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    std::stringstream text;
    text << input.rdbuf();
    return text.str();
}

Json ReadJson(const fs::path& path) { return Json::parse(ReadText(path)); }

void WriteText(const fs::path& path, const std::string& text)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

struct Project
{
    fs::path root;
    fs::path outside;
    Project()
    {
        const auto name = std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "-" +
            ::testing::UnitTest::GetInstance()->current_test_info()->name();
        root = fs::temp_directory_path() / ("saga-sounds-" + name);
        outside = fs::temp_directory_path() / ("saga-sound-files-" + name);
        fs::remove_all(root);
        fs::remove_all(outside);
        WriteText(root / "MyGame.sagaproj",
                  R"({"assets": [], "displayName": "MyGame", "projectId": "x", "scenes": [], "uiDocuments": []})");
    }
    ~Project()
    {
        fs::remove_all(root);
        fs::remove_all(outside);
    }
};
} // namespace

TEST(ProjectSoundsTests, ADroppedSoundFileIsNamedAfterTheFileAndListedInTheProject)
{
    Project project;
    WriteText(project.outside / "Kapı Gıcırtısı.WAV", "RIFF-one");
    const auto added = SagaEditor::AddSoundFile(project.root, project.outside / "Kapı Gıcırtısı.WAV");
    ASSERT_EQ(added.failure, "");
    EXPECT_EQ(added.name, "kapi-gicirtisi");
    EXPECT_NE(added.note.find("PlaySound(\"kapi-gicirtisi\")"), std::string::npos) << added.note;
    EXPECT_EQ(ReadText(project.root / "Content/Audio/kapi-gicirtisi.wav"), "RIFF-one");

    const auto bank = ReadJson(project.root / SagaEditor::kProjectSoundBank);
    EXPECT_EQ(bank["version"], 1);
    EXPECT_EQ(bank["events"]["kapi-gicirtisi"]["clips"], Json::array({"kapi-gicirtisi.wav"}));
    const auto manifest = ReadJson(project.root / "MyGame.sagaproj");
    ASSERT_EQ(manifest["audioBanks"].size(), 1u);
    EXPECT_EQ(manifest["audioBanks"][0]["id"], "my-game.sounds");
    EXPECT_EQ(manifest["audioBanks"][0]["kind"], "audio-bank");
    EXPECT_EQ(manifest["audioBanks"][0]["path"], "Content/Audio/sounds.bank.json");
    EXPECT_EQ(manifest["displayName"], "MyGame") << "the rest of the project stays";
    // The project file keeps its fields in order by name.
    const auto text = ReadText(project.root / "MyGame.sagaproj");
    EXPECT_LT(text.find("\"assets\""), text.find("\"audioBanks\""));
    EXPECT_LT(text.find("\"audioBanks\""), text.find("\"displayName\""));
    EXPECT_EQ(SagaEditor::ProjectSoundNames(project.root), std::vector<std::string>{"kapi-gicirtisi"});
}

TEST(ProjectSoundsTests, TheSameFileTwiceKeepsItsNameAndAnotherFileOfThatNameGetsANewOne)
{
    Project project;
    WriteText(project.outside / "jump.ogg", "OggS-one");
    WriteText(project.outside / "other/jump.ogg", "OggS-two");
    ASSERT_EQ(SagaEditor::AddSoundFile(project.root, project.outside / "jump.ogg").name, "jump");
    const auto again = SagaEditor::AddSoundFile(project.root, project.outside / "jump.ogg");
    EXPECT_EQ(again.failure, "");
    EXPECT_EQ(again.name, "jump");
    const auto other = SagaEditor::AddSoundFile(project.root, project.outside / "other/jump.ogg");
    EXPECT_EQ(other.name, "jump-2");
    EXPECT_EQ(ReadText(project.root / "Content/Audio/jump-2.ogg"), "OggS-two");
    EXPECT_EQ(ReadJson(project.root / "MyGame.sagaproj")["audioBanks"].size(), 1u);
    EXPECT_EQ(SagaEditor::ProjectSoundNames(project.root), (std::vector<std::string>{"jump", "jump-2"}));
}

TEST(ProjectSoundsTests, OnlySoundFilesGoIn)
{
    Project project;
    WriteText(project.outside / "notes.txt", "hello");
    WriteText(project.outside / "empty.wav", "");
    EXPECT_FALSE(SagaEditor::AddSoundFile(project.root, project.outside / "notes.txt").failure.empty());
    EXPECT_FALSE(SagaEditor::AddSoundFile(project.root, project.outside / "empty.wav").failure.empty());
    EXPECT_FALSE(SagaEditor::AddSoundFile(project.root, project.outside / "missing.mp3").failure.empty());
    EXPECT_FALSE(fs::exists(project.root / "Content/Audio"));
    EXPECT_FALSE(ReadJson(project.root / "MyGame.sagaproj").contains("audioBanks"));
}

TEST(ProjectSoundsTests, SagasOwnSoundsComeOnceAndAKitPartFindsThemInItsScript)
{
    Project project;
    const fs::path saga = fs::path(SAGA_SOURCE_ROOT) / "Engine/Content/Editor/SagaAssets/Saga/Sounds";
    ASSERT_EQ(SagaEditor::AddSagaSounds(project.root, saga), "");
    ASSERT_EQ(SagaEditor::AddSagaSounds(project.root, saga), "") << "a second time changes nothing";
    const auto manifest = ReadJson(project.root / "MyGame.sagaproj");
    ASSERT_EQ(manifest["audioBanks"].size(), 1u);
    EXPECT_EQ(manifest["audioBanks"][0]["id"], SagaEditor::kSagaSoundBankId);
    EXPECT_EQ(manifest["audioBanks"][0]["path"], "Content/Audio/Saga/saga.bank.json");
    const auto names = SagaEditor::ProjectSoundNames(project.root);
    for (const auto* sound : {"saga.coin", "saga.jump", "saga.hurt", "saga.win", "saga.lose", "saga.click",
                              "saga.pop", "saga.key", "saga.step", "saga.whoosh"})
    {
        EXPECT_NE(std::find(names.begin(), names.end(), sound), names.end()) << sound;
        const auto clip = std::string(sound).substr(5) + ".wav";
        EXPECT_EQ(ReadText(project.root / "Content/Audio/Saga" / clip), ReadText(saga / clip)) << clip;
    }
    // A creator's own sound goes into its own bank beside them.
    WriteText(project.outside / "Boing.mp3", "ID3-boing");
    EXPECT_EQ(SagaEditor::AddSoundFile(project.root, project.outside / "Boing.mp3").name, "boing");
    EXPECT_EQ(ReadJson(project.root / "MyGame.sagaproj")["audioBanks"].size(), 2u);

    EXPECT_TRUE(SagaEditor::PlaysSagaSound("    PlaySound(\"saga.coin\");"));
    EXPECT_TRUE(SagaEditor::PlaysSagaSound("Sound.Play(\"saga.win\");"));
    EXPECT_TRUE(SagaEditor::PlaysSagaSound("Audio.PlayMusic(\"saga.music\", 1);"));
    EXPECT_FALSE(SagaEditor::PlaysSagaSound("PlaySound(\"boing\");"));
}

TEST(ProjectSoundsTests, EverySoundAKitPartPlaysIsOneOfSagasOwn)
{
    Project project;
    const fs::path saga = fs::path(SAGA_SOURCE_ROOT) / "Engine/Content/Editor/SagaAssets/Saga/Sounds";
    ASSERT_EQ(SagaEditor::AddSagaSounds(project.root, saga), "");
    const auto names = SagaEditor::ProjectSoundNames(project.root);
    const std::regex played(R"re(PlaySound\(([^)]*)\))re");
    const std::regex named(R"re("([^"]+)")re");
    int sounds = 0;
    for (const auto& part : SagaEditor::SagaKitItems())
        for (const auto& script : part.scripts)
            for (auto call = std::sregex_iterator(script.source.begin(), script.source.end(), played);
                 call != std::sregex_iterator(); ++call)
            {
                const auto arguments = (*call)[1].str();
                for (auto name = std::sregex_iterator(arguments.begin(), arguments.end(), named);
                     name != std::sregex_iterator(); ++name, ++sounds)
                    EXPECT_NE(std::find(names.begin(), names.end(), (*name)[1].str()), names.end())
                        << part.key << " plays " << (*name)[1].str();
                EXPECT_TRUE(SagaEditor::PlaysSagaSound(script.source)) << part.key;
            }
    EXPECT_GT(sounds, 20) << "the Kit's coins, players, hazards and goals make sounds";
}

TEST(ProjectSoundsTests, AnOlderCopyOfSagasSoundsGetsTheNewOnesAndKeepsTheCreatorsChanges)
{
    Project project;
    const fs::path saga = fs::path(SAGA_SOURCE_ROOT) / "Engine/Content/Editor/SagaAssets/Saga/Sounds";
    ASSERT_EQ(SagaEditor::AddSagaSounds(project.root, saga), "");
    const auto folder = project.root / "Content/Audio/Saga";
    // A copy from before Saga had music, with the coin sound changed by hand.
    auto bank = ReadJson(folder / "saga.bank.json");
    bank["events"].erase("saga.music");
    bank["events"]["saga.coin"]["gain"] = 0.3;
    WriteText(folder / "saga.bank.json", bank.dump(2));
    fs::remove(folder / "music.wav");
    WriteText(folder / "coin.wav", "my own coin");

    ASSERT_EQ(SagaEditor::AddSagaSounds(project.root, saga), "");
    const auto updated = ReadJson(folder / "saga.bank.json");
    EXPECT_TRUE(updated["events"].contains("saga.music"));
    EXPECT_EQ(updated["events"]["saga.coin"]["gain"], 0.3);
    EXPECT_EQ(ReadText(folder / "music.wav"), ReadText(saga / "music.wav"));
    EXPECT_EQ(ReadText(folder / "coin.wav"), "my own coin");
    EXPECT_EQ(ReadJson(project.root / "MyGame.sagaproj")["audioBanks"].size(), 1u);
}

TEST(ProjectSoundsTests, ASoundIsFoundInTheBankThatHoldsIt)
{
    Project project;
    WriteText(project.outside / "Door Creak.wav", "RIFF");
    const auto added = SagaEditor::AddSoundFile(project.root, project.outside / "Door Creak.wav");
    ASSERT_EQ(added.failure, "");
    const auto bank = SagaEditor::ProjectSoundBankWith(project.root, added.name);
    ASSERT_TRUE(bank);
    EXPECT_EQ(bank->generic_string(), (project.root / "Content/Audio/sounds.bank.json").generic_string());
    EXPECT_FALSE(SagaEditor::ProjectSoundBankWith(project.root, "saga.coin"));
    EXPECT_EQ(SagaEditor::SoundNamesOfBank(project.root / "Content/Audio/sounds.bank.json"),
              std::vector<std::string>{added.name});
    EXPECT_TRUE(SagaEditor::SoundNamesOfBank(project.root / "missing.json").empty());
}
