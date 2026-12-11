// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <chrono>
#include <filesystem>
#include <format>
#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "common/common_funcs.h"
#include "common/fs/path_util.h"
#include "core/core.h"
#include "core/file_sys/savedata_factory.h"
#include "core/file_sys/vfs/vfs_real.h"

namespace FileSys {
namespace {

constexpr ProgramId TestProgramId = 0x0100BEE017FC0000;

class TestSaveDirectory : Common::NonCopyable, Common::NonMoveable {
public:
    TestSaveDirectory()
        : temporary_parent(std::filesystem::canonical(std::filesystem::temp_directory_path())) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = temporary_parent / ("eden-savedata-test-" + std::to_string(stamp));
        REQUIRE(std::filesystem::create_directory(root));
        dir = fs.OpenDirectory(root.string(), OpenMode::ReadWrite);
        REQUIRE(dir != nullptr);
    }

    ~TestSaveDirectory() {
        dir.reset();
        std::error_code error;
        const auto resolved_root = std::filesystem::weakly_canonical(root, error);
        if (!error && resolved_root.parent_path() == temporary_parent) {
            std::filesystem::remove_all(root, error);
        }
    }

    const VirtualDir& Get() const {
        return dir;
    }

private:
    const std::filesystem::path temporary_parent;
    std::filesystem::path root;
    RealVfsFilesystem fs;
    VirtualDir dir;
};

std::string CachePath(const VirtualDir& dir, u64 title_id, u16 index) {
    return SaveDataFactory::GetFullPath(TestProgramId, dir, SaveDataSpaceId::User,
                                        SaveDataType::Cache, title_id, {}, 0, index);
}

std::vector<u16> ListedIndices(const SaveDataFactory& factory) {
    std::vector<u16> indices;
    for (const auto& [index, storage] : factory.ListCacheStorages(SaveDataSpaceId::User, 0)) {
        REQUIRE(storage != nullptr);
        indices.push_back(index);
    }
    return indices;
}

} // namespace

TEST_CASE("Cache storage path resolves title id 0 and includes the index", "[core][file_sys]") {
    TestSaveDirectory save;
    REQUIRE(CachePath(save.Get(), 0, 0) == "/user/save/cachestorage/0100BEE017FC0000/0");
    REQUIRE(CachePath(save.Get(), 0, 8) == "/user/save/cachestorage/0100BEE017FC0000/8");
    REQUIRE(CachePath(save.Get(), TestProgramId, 3) ==
            "/user/save/cachestorage/0100BEE017FC0000/3");
}

TEST_CASE("Cache storage index 0 falls back to legacy folders", "[core][file_sys]") {
    TestSaveDirectory save;
    const auto& dir = save.Get();

    SECTION("Shared legacy folder") {
        REQUIRE(dir->CreateDirectoryRelative("/user/save/cache/0000000000000000") != nullptr);
        REQUIRE(CachePath(dir, 0, 0) == "/user/save/cache/0000000000000000");
        REQUIRE(CachePath(dir, 0, 1) == "/user/save/cachestorage/0100BEE017FC0000/1");
    }

    SECTION("Own legacy folder is preferred over the shared one") {
        REQUIRE(dir->CreateDirectoryRelative("/user/save/cache/0000000000000000") != nullptr);
        REQUIRE(dir->CreateDirectoryRelative("/user/save/cache/0100BEE017FC0000") != nullptr);
        REQUIRE(CachePath(dir, 0, 0) == "/user/save/cache/0100BEE017FC0000");
    }

    SECTION("New folder is preferred over legacy folders") {
        REQUIRE(dir->CreateDirectoryRelative("/user/save/cache/0000000000000000") != nullptr);
        REQUIRE(dir->CreateDirectoryRelative("/user/save/cachestorage/0100BEE017FC0000/0") !=
                nullptr);
        REQUIRE(CachePath(dir, 0, 0) == "/user/save/cachestorage/0100BEE017FC0000/0");
    }
}

TEST_CASE("Cache storage creation keeps legacy data in place", "[core][file_sys]") {
    TestSaveDirectory save;
    const auto& dir = save.Get();
    const auto legacy = dir->CreateDirectoryRelative("/user/save/cache/0000000000000000");
    REQUIRE(legacy != nullptr);
    REQUIRE(legacy->CreateFile("json.cache") != nullptr);

    Core::System system;
    const SaveDataFactory factory{system, TestProgramId, dir};
    auto attribute = SaveDataAttribute::Make(0, SaveDataType::Cache, {}, 0, 0);

    const auto index_0 = factory.Create(SaveDataSpaceId::User, attribute);
    REQUIRE(index_0 != nullptr);
    REQUIRE(index_0->GetFile("json.cache") != nullptr);
    REQUIRE(dir->GetDirectoryRelative("/user/save/cachestorage") == nullptr);

    attribute.index = 2;
    const auto index_2 = factory.Open(SaveDataSpaceId::User, attribute);
    REQUIRE(index_2 != nullptr);
    REQUIRE(index_2->GetFile("json.cache") == nullptr);
    REQUIRE(dir->GetDirectoryRelative("/user/save/cachestorage/0100BEE017FC0000/2") != nullptr);
}

TEST_CASE("Cache storage can be created with an explicit program id", "[core][file_sys]") {
    TestSaveDirectory save;
    const auto& dir = save.Get();

    // AM creates cache storage through a factory without a program id of its own.
    Core::System system;
    const SaveDataFactory factory{system, 0, dir};
    const auto attribute = SaveDataAttribute::Make(TestProgramId, SaveDataType::Cache, {}, 0, 3);

    const auto created = factory.Create(SaveDataSpaceId::User, attribute);
    REQUIRE(created != nullptr);
    REQUIRE(created->CreateFile("json.cache") != nullptr);
    REQUIRE(dir->GetDirectoryRelative("/user/save/cachestorage/0100BEE017FC0000/3") != nullptr);

    // Creating it again keeps the existing contents.
    const auto created_again = factory.Create(SaveDataSpaceId::User, attribute);
    REQUIRE(created_again != nullptr);
    REQUIRE(created_again->GetFile("json.cache") != nullptr);
}

TEST_CASE("Cache storages of a program are listed by index", "[core][file_sys]") {
    TestSaveDirectory save;
    const auto& dir = save.Get();
    Core::System system;
    const SaveDataFactory factory{system, TestProgramId, dir};

    SECTION("No cache storage exists") {
        REQUIRE(ListedIndices(factory).empty());
    }

    SECTION("Only folders named by a valid index are listed") {
        for (const auto* name : {"8", "0", "2", "01", "2x", "abc", "-1", "70000"}) {
            REQUIRE(dir->CreateDirectoryRelative(std::format(
                        "/user/save/cachestorage/0100BEE017FC0000/{}", name)) != nullptr);
        }
        REQUIRE(ListedIndices(factory) == std::vector<u16>{0, 2, 8});
    }

    SECTION("Legacy folder is listed as index 0") {
        REQUIRE(dir->CreateDirectoryRelative("/user/save/cache/0000000000000000") != nullptr);
        REQUIRE(dir->CreateDirectoryRelative("/user/save/cachestorage/0100BEE017FC0000/1") !=
                nullptr);
        REQUIRE(ListedIndices(factory) == std::vector<u16>{0, 1});
    }

    SECTION("Index 0 is listed once when both new and legacy folders exist") {
        REQUIRE(dir->CreateDirectoryRelative("/user/save/cache/0000000000000000") != nullptr);
        REQUIRE(dir->CreateDirectoryRelative("/user/save/cachestorage/0100BEE017FC0000/0") !=
                nullptr);
        REQUIRE(ListedIndices(factory) == std::vector<u16>{0});
    }

    SECTION("Cache storages of other programs are not listed") {
        REQUIRE(dir->CreateDirectoryRelative("/user/save/cachestorage/0100000000010000/3") !=
                nullptr);
        REQUIRE(ListedIndices(factory).empty());
    }
}

TEST_CASE("Cache storage folders of a program resolve below the NAND root", "[core][file_sys]") {
    // The frontend removes these folders, so they must never resolve to the NAND root itself or to
    // the legacy folder that all titles shared.
    const auto nand_dir = std::filesystem::temp_directory_path() / "eden_nand";
    const auto root = Common::FS::ConcatPathSafe(
        nand_dir, SaveDataFactory::GetCacheStorageRoot(SaveDataSpaceId::User, TestProgramId));
    const auto legacy = Common::FS::ConcatPathSafe(
        nand_dir, SaveDataFactory::GetLegacyCacheStoragePath(SaveDataSpaceId::User, TestProgramId));

    REQUIRE(root == (nand_dir / "user/save/cachestorage/0100BEE017FC0000").lexically_normal());
    REQUIRE(legacy == (nand_dir / "user/save/cache/0100BEE017FC0000").lexically_normal());
}

TEST_CASE("Account and device save paths are unchanged", "[core][file_sys]") {
    TestSaveDirectory save;
    const u128 user_id{0x1122334455667788, 0x99AABBCCDDEEFF00};

    REQUIRE(SaveDataFactory::GetFullPath(TestProgramId, save.Get(), SaveDataSpaceId::User,
                                         SaveDataType::Account, 0, user_id, 0) ==
            std::format("/user/save/0000000000000000/{:016X}{:016X}/{:016X}", user_id[1],
                        user_id[0], TestProgramId));
    REQUIRE(SaveDataFactory::GetFullPath(TestProgramId, save.Get(), SaveDataSpaceId::User,
                                         SaveDataType::Device, 0, {}, 0) ==
            std::format("/user/save/0000000000000000/{:032X}/{:016X}", 0, TestProgramId));
}

} // namespace FileSys
