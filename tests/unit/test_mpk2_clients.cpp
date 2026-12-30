#include "test.h"
#include "temp_dir.h"
#include "core/audio_data.h"
#include "core/config.h"
#include "core/me_language.h"
#include "core/vfs.h"
#include "../../tools/mpk2.h"
#include <fstream>

TEST(mpk2_clients_card_error) {
    namespace fs = std::filesystem;
    amrtest::TempDir tmp("card-error-XXXXXX");
    const auto root = fs::path(tmp.path);
    auto write = [&](const char* path) {
        fs::create_directories((root / path).parent_path());
        std::ofstream(root / path) << "[Section]\nKey=Value\n";
    };
    write("src/file");
    write("audio/INT/audio.vap");
    write("Engine/Config/BaseEngine.ini");
    write("TdGame/Config/DefaultEngine.ini");
    for (auto owner : {"Engine","TdGame"}) {
        write((std::string(owner) + "/Localization/INT/Game.int").c_str());
    }
    write("TdGame/Localization/POR/Game.por");
    const auto archive = (root / "bad.mpk2").string();
    amr::mpk2::pack(archive, {root / "src", {}});
    amr::ConfigDb db;
    std::string error;
    const auto audio = (root / "audio").generic_string();
    CHECK(amr::me_voice_dir(audio, amr::MeHudLanguage::FRA) == audio + "/INT");
    CHECK(!amr::AudioBank::open(audio + "/FRA/audio.vap", error) && error.empty());
    CHECK(amr::load_pc_config(root.generic_string(), "POR", &db, &error, false));
    CHECK(amr::vfs::mount_pack(archive, audio + "/FRA"));
    fs::resize_file(archive, amr::mpk2::headerSize);
    try {
        amr::me_voice_dir(audio, amr::MeHudLanguage::FRA);
        CHECK(false);
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("Cannot read voice") != std::string::npos);
    }
    CHECK(!amr::AudioBank::open(audio + "/FRA/audio.vap", error) && !error.empty());
    amr::vfs::unmount_pack(archive);
    fs::remove(archive);
    amr::mpk2::pack(archive, {root / "src", {}});
    CHECK(amr::vfs::mount_pack(archive, (root / "Engine/Localization/POR").generic_string()));
    fs::resize_file(archive, amr::mpk2::headerSize);
    CHECK(!amr::load_pc_config(root.generic_string(), "POR", &db, &error, false));
    CHECK(error == "cannot list Engine/Localization/POR");
    amr::vfs::unmount_pack(archive);
}
