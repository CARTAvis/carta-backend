/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <sys/stat.h>

#include <casacore/casa/Exceptions/Error.h>
#include <nlohmann/json.hpp>

#include "FileList/FileExtInfoLoader.h"
#include "FileList/FileInfoLoader.h"
#include "ImageData/Zarr/CartaZarrImage.h"
#include "ImageData/Zarr/ZarrContext.h"
#include "ImageData/Zarr/ZarrLoader.h"
#include "ImageData/Zarr/ZarrStores.h"
#include "Util/Casacore.h"

using namespace carta;
using carta::zarr::AxisRole;

namespace fs = std::filesystem;

namespace {

const fs::path kZarrFixture{ZARR_PIXEL_FIXTURE};

std::string ReadText(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

void WriteText(const fs::path& path, const std::string& text) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream << text;
}

} // namespace

class ZarrStoresTest : public ::testing::Test {
public:
    void SetUp() override {
        if (!fs::exists(kZarrFixture)) {
            GTEST_SKIP() << "carta-zarr pixel fixture not found at " << kZarrFixture;
        }
        _scratch = fs::temp_directory_path() / ("carta_zarr_stores_" + std::to_string(::getpid()));
        fs::remove_all(_scratch);
        fs::create_directories(_scratch);
        ForgetEverything();
    }

    void TearDown() override {
        ForgetEverything();
        std::error_code error;
        fs::remove_all(_scratch, error);
    }

    // A copy of the pixel fixture, an image store
    fs::path AStore(const std::string& name = "store.zarr") {
        const auto store = _scratch / name;
        fs::copy(kZarrFixture, store, fs::copy_options::recursive);
        return store;
    }

    // A copy of the pixel fixture whose root metadata no longer has `key`
    fs::path AStoreWithout(const std::string& name, const std::string& key) {
        const auto store = AStore(name);
        auto text = ReadText(store / "zarr.json");
        const auto quoted = "\"" + key + "\"";
        const auto at = text.find(quoted);
        EXPECT_NE(at, std::string::npos) << key;
        text.replace(at, quoted.size(), "\"not_" + key + "\"");
        WriteText(store / "zarr.json", text);
        return store;
    }

    // An XRADIO image store without the coordinate system every image needs
    fs::path AMalformedStore() {
        return AStoreWithout("malformed.zarr", "coordinate_system_info");
    }

    // A copy of the pixel fixture with each `from` in the root's or SKY's metadata replaced by `to`
    fs::path AStoreEdited(const std::string& name, const std::vector<std::pair<std::string, std::string>>& edits) {
        const auto store = AStore(name);
        for (const auto& [from, to] : edits) {
            bool found = false;
            for (const auto& file : {store / "zarr.json", store / "SKY" / "zarr.json"}) {
                auto text = ReadText(file);
                const auto at = text.find(from);
                if (at != std::string::npos) {
                    text.replace(at, from.size(), to);
                    WriteText(file, text);
                    found = true;
                }
            }
            EXPECT_TRUE(found) << from;
        }
        return store;
    }

    // A copy of the pixel fixture with a second image, POINT_SPREAD_FUNCTION, made from SKY
    fs::path AStoreOfTwoImages(const std::string& name) {
        const auto store = AStore(name);
        const auto psf = store / "POINT_SPREAD_FUNCTION";
        fs::copy(store / "SKY", psf, fs::copy_options::recursive);
        auto metadata = nlohmann::json::parse(ReadText(psf / "zarr.json"));
        metadata["attributes"]["type"] = "point_spread_function";
        metadata["attributes"].erase("flag");
        WriteText(psf / "zarr.json", metadata.dump());
        auto root = nlohmann::json::parse(ReadText(store / "zarr.json"));
        root["attributes"]["data_groups"]["base"]["point_spread_function"] = "POINT_SPREAD_FUNCTION";
        WriteText(store / "zarr.json", root.dump());
        return store;
    }

    // An XRADIO image store naming the schema version `version`
    fs::path AStoreNaming(const std::string& version) {
        return AStoreEdited("v" + version + ".zarr", {{R"("schema_version": "0.0.2")", R"("schema_version": ")" + version + "\""}});
    }

    // An XRADIO image store naming no schema version, as XRADIO 1.2.4 and earlier wrote
    fs::path AnUnversionedStore() {
        return AStoreWithout("unversioned.zarr", "schema_version");
    }

    // A valid Zarr v3 group that is not an image
    fs::path AZarrOfSomethingElse() {
        const auto store = _scratch / "other.zarr";
        fs::create_directories(store);
        WriteText(store / "zarr.json", R"({"zarr_format": 3, "node_type": "group", "attributes": {"type": "visibilities"}})");
        return store;
    }

    // Root metadata that does not parse
    fs::path AnUnparseableRoot() {
        const auto store = _scratch / "unparseable.zarr";
        fs::create_directories(store);
        WriteText(store / "zarr.json", "{ this is not json");
        return store;
    }

    static void ForgetEverything() {
        ZarrStores::Instance().Clear();
    }

    // Append to a chunk file several levels below the root, which changes no directory timestamp
    static void GrowAChunk(const fs::path& store, std::size_t bytes) {
        for (const auto& entry : fs::recursive_directory_iterator(store / "SKY" / "c")) {
            if (entry.is_regular_file()) {
                std::ofstream stream(entry.path(), std::ios::binary | std::ios::app);
                stream << std::string(bytes, 'x');
                return;
            }
        }
        ADD_FAILURE() << "no chunk file in " << store;
    }

    static int64_t FileInfoSize(const fs::path& store) {
        CARTA::FileInfo file_info;
        FileInfoLoader(store.string(), CARTA::FileType::ZARR).FillFileInfo(file_info);
        return file_info.size();
    }

    fs::path _scratch;
};

TEST_F(ZarrStoresTest, AStoreIsOpenedOnceAndOffersItsImages) {
    const auto probe = ZarrStores::Instance().Probe(AStore().string());
    EXPECT_TRUE(probe->is_zarr);
    EXPECT_TRUE(probe->dataset.has_value());
    ASSERT_EQ(probe->offered.size(), 1);
    EXPECT_EQ(probe->offered.front(), "SKY");
    EXPECT_TRUE(probe->why_not_openable.empty());
}

// A malformed image store is listed as an image, and selecting or opening it says why it is broken
TEST_F(ZarrStoresTest, AMalformedStoreIsAnImageThatSaysWhyItWillNotOpen) {
    const auto store = AMalformedStore().string();

    const auto probe = ZarrStores::Instance().Probe(store);
    EXPECT_TRUE(probe->is_zarr);
    EXPECT_FALSE(probe->dataset.has_value());
    EXPECT_NE(probe->why_not_openable.find("coordinate_system_info"), std::string::npos) << probe->why_not_openable;

    std::string message;
    EXPECT_EQ(FolderImageType(store, message), CARTA::FileType::ZARR);

    CARTA::FileInfo file_info;
    FileInfoLoader loader(store);
    EXPECT_FALSE(loader.FillFileInfo(file_info));
    EXPECT_EQ(file_info.type(), CARTA::FileType::ZARR);
    EXPECT_NE(loader.Message().find(probe->why_not_openable), std::string::npos) << loader.Message();

    try {
        CartaZarrImage image(store);
        FAIL() << "a malformed store opened";
    } catch (const casacore::AipsError& error) {
        EXPECT_NE(std::string(error.getMesg()).find(probe->why_not_openable), std::string::npos) << error.getMesg();
    }
}

// carta-zarr reads a store that names its XRADIO image schema version. A store naming none is listed as an image, and
// selecting or opening it says what carta-zarr said: which versions it is tested with, and how to write the store again
TEST_F(ZarrStoresTest, AStoreNamingNoSchemaVersionIsAnImageThatSaysWhyItWillNotOpen) {
    const auto store = AnUnversionedStore().string();

    const auto probe = ZarrStores::Instance().Probe(store);
    EXPECT_TRUE(probe->is_zarr);
    EXPECT_FALSE(probe->dataset.has_value());
    EXPECT_NE(probe->why_not_openable.find("names no XRADIO image schema version"), std::string::npos) << probe->why_not_openable;
    EXPECT_NE(probe->why_not_openable.find("XRADIO 1.2.5"), std::string::npos) << probe->why_not_openable;

    std::string message;
    EXPECT_EQ(FolderImageType(store, message), CARTA::FileType::ZARR);

    CARTA::FileInfo file_info;
    FileInfoLoader loader(store);
    EXPECT_FALSE(loader.FillFileInfo(file_info));
    EXPECT_NE(loader.Message().find(probe->why_not_openable), std::string::npos) << loader.Message();

    try {
        CartaZarrImage image(store);
        FAIL() << "a store naming no schema version opened";
    } catch (const casacore::AipsError& error) {
        EXPECT_NE(std::string(error.getMesg()).find(probe->why_not_openable), std::string::npos) << error.getMesg();
    }
}

// A store naming a schema version carta-zarr is not tested with opens, and its image has a note that says so
TEST_F(ZarrStoresTest, AStoreNamingAnUntestedSchemaVersionOpensWithANote) {
    for (const std::string version : {"0.0.3", "0.0.99", "0.1"}) {
        SCOPED_TRACE(version);
        const auto store = AStoreNaming(version).string();
        const auto probe = ZarrStores::Instance().Probe(store);
        EXPECT_TRUE(probe->is_zarr);
        ASSERT_TRUE(probe->dataset.has_value()) << probe->why_not_openable;

        CartaZarrImage image(store);
        const auto& notes = image.Notes();
        if (version == "0.0.3") {
            EXPECT_TRUE(notes.empty()) << notes.front().brief;
        } else {
            ASSERT_EQ(notes.size(), 1u);
            EXPECT_EQ(notes.front().brief, "untested_schema_version");
            EXPECT_NE(notes.front().detail.find(version), std::string::npos) << notes.front().detail;
        }
    }
}

// A store naming an untested schema version, in which carta-zarr recognizes no image, may name its images as a later
// schema does. It is listed as an image, and selecting it says why it will not open.
TEST_F(ZarrStoresTest, AStoreOfAnUntestedSchemaVersionWithNoImageItRecognizesSaysWhy) {
    const auto store =
        AStoreEdited("renamed.zarr", {{R"("schema_version": "0.0.2")", R"("schema_version": "0.0.99")"},
                                         {R"("sky": "SKY")", R"("sky_image": "SKY")"}, {R"("type": "sky")", R"("type": "sky_image")"}})
            .string();

    const auto probe = ZarrStores::Instance().Probe(store);
    EXPECT_TRUE(probe->is_zarr);
    EXPECT_FALSE(probe->dataset.has_value());
    EXPECT_NE(probe->why_not_openable.find("0.0.99"), std::string::npos) << probe->why_not_openable;

    std::string message;
    EXPECT_EQ(FolderImageType(store, message), CARTA::FileType::ZARR);
}

// A store of complex images is not an image CARTA opens. At a tested version it is a plain folder. At an untested
// version it is listed, because carta-zarr's reason then also names the version.
TEST_F(ZarrStoresTest, AStoreOfComplexImagesIsListedOnlyAtAnUntestedVersion) {
    for (const std::string version : {"0.0.3", "0.0.99"}) {
        SCOPED_TRACE(version);
        const auto store =
            AStoreEdited("complex" + version + ".zarr", {{R"("schema_version": "0.0.2")", R"("schema_version": ")" + version + "\""},
                                                            {R"("data_type": "float32")", R"("data_type": "complex64")"}})
                .string();
        const auto probe = ZarrStores::Instance().Probe(store);
        EXPECT_FALSE(probe->dataset.has_value());
        if (version == "0.0.3") {
            EXPECT_FALSE(probe->is_zarr) << probe->why_not_openable;
        } else {
            EXPECT_TRUE(probe->is_zarr);
            EXPECT_NE(probe->why_not_openable.find("Complex"), std::string::npos) << probe->why_not_openable;
            EXPECT_NE(probe->why_not_openable.find(version), std::string::npos) << probe->why_not_openable;
        }
    }
}

// Zarr that is not an image dataset is a plain folder, whatever schema version it names
TEST_F(ZarrStoresTest, AZarrStoreOfSomethingElseIsNotAnImage) {
    const auto store = AZarrOfSomethingElse().string();
    const auto probe = ZarrStores::Instance().Probe(store);
    EXPECT_FALSE(probe->is_zarr);
    EXPECT_FALSE(probe->dataset.has_value());

    std::string message;
    EXPECT_NE(FolderImageType(store, message), CARTA::FileType::ZARR);

    const auto versioned = _scratch / "other-versioned.zarr";
    fs::create_directories(versioned);
    WriteText(versioned / "zarr.json",
        R"({"zarr_format": 3, "node_type": "group", "attributes": {"type": "visibilities", "schema_version": "4.0.0"}})");
    const auto versioned_probe = ZarrStores::Instance().Probe(versioned.string());
    EXPECT_FALSE(versioned_probe->is_zarr) << versioned_probe->why_not_openable;
    EXPECT_NE(FolderImageType(versioned.string(), message), CARTA::FileType::ZARR);
}

// Root metadata that does not parse is not recognized as an image
TEST_F(ZarrStoresTest, AnUnparseableRootIsNotAnImage) {
    const auto store = AnUnparseableRoot().string();
    const auto probe = ZarrStores::Instance().Probe(store);
    EXPECT_FALSE(probe->is_zarr);

    std::string message;
    EXPECT_NE(FolderImageType(store, message), CARTA::FileType::ZARR);
}

// Reading a named pipe waits until something writes to it. A store with one in place of a metadata file is
// not read, so the file list does not hang.
TEST_F(ZarrStoresTest, AStoreWithANamedPipeForMetadataIsNotRead) {
    for (const auto& node : {fs::path(), fs::path("SKY")}) {
        const auto store = AStore("pipe" + node.string() + ".zarr");
        const auto metadata = store / node / "zarr.json";
        fs::remove(metadata);
        ASSERT_EQ(::mkfifo(metadata.c_str(), 0600), 0) << metadata;
        const auto probe = ZarrStores::Instance().Probe(store.string());
        EXPECT_FALSE(probe->is_zarr) << metadata;
        EXPECT_FALSE(probe->dataset.has_value()) << metadata;
    }
}

// Consolidated metadata can name an image whose node was removed later. That image is not offered.
TEST_F(ZarrStoresTest, AnImageWithoutItsMetadataFileIsNotOffered) {
    const auto store = AStoreOfTwoImages("consolidated.zarr");
    auto root = nlohmann::json::parse(ReadText(store / "zarr.json"));
    nlohmann::json nodes = nlohmann::json::object();
    for (const auto& entry : fs::directory_iterator(store)) {
        if (entry.is_directory()) {
            nodes[entry.path().filename().string()] = nlohmann::json::parse(ReadText(entry.path() / "zarr.json"));
        }
    }
    root["consolidated_metadata"] = {{"kind", "inline"}, {"must_understand", false}, {"metadata", nodes}};
    WriteText(store / "zarr.json", root.dump());
    ASSERT_EQ(ZarrStores::Instance().Probe(store.string())->offered, (std::vector<std::string>{"SKY", "POINT_SPREAD_FUNCTION"}));

    ForgetEverything();
    fs::remove(store / "POINT_SPREAD_FUNCTION" / "zarr.json");
    auto probe = ZarrStores::Instance().Probe(store.string());
    EXPECT_EQ(probe->offered, std::vector<std::string>{"SKY"});
    std::string reason;
    EXPECT_FALSE(probe->OpenImage("POINT_SPREAD_FUNCTION", reason).has_value());
    EXPECT_NE(reason.find("no metadata file"), std::string::npos) << reason;
    EXPECT_FALSE(probe->OpenImage("NOT_AN_IMAGE", reason).has_value());
    EXPECT_NE(reason.find("is not offered"), std::string::npos) << reason;
    EXPECT_TRUE(probe->OpenImage("SKY", reason).has_value()) << reason;

    ForgetEverything();
    fs::remove(store / "SKY" / "zarr.json");
    probe = ZarrStores::Instance().Probe(store.string());
    EXPECT_TRUE(probe->offered.empty());
    EXPECT_FALSE(probe->why_not_openable.empty());
}

TEST_F(ZarrStoresTest, AFolderWithoutZarrMetadataIsNotKept) {
    ZarrStores stores(4, std::chrono::seconds(30));
    const auto folder = _scratch / "plain";
    fs::create_directories(folder / "sub");
    WriteText(folder / "table.dat", "not zarr");

    const auto first = stores.Probe(folder.string());
    EXPECT_FALSE(first->is_zarr);
    EXPECT_NE(stores.Probe(folder.string()), first);
}

TEST_F(ZarrStoresTest, ManyPlainFoldersDoNotForgetAStore) {
    ZarrStores stores(2, std::chrono::seconds(30));
    const auto store = AStore().string();
    const auto first = stores.Probe(store);
    for (int i = 0; i < 5; ++i) {
        const auto folder = _scratch / ("plain" + std::to_string(i));
        fs::create_directories(folder);
        EXPECT_FALSE(stores.Probe(folder.string())->is_zarr);
    }
    EXPECT_EQ(stores.Probe(store), first);
}

TEST_F(ZarrStoresTest, AFileIsNotAStore) {
    const auto file = _scratch / "zarr.json";
    fs::copy_file(kZarrFixture / "zarr.json", file);
    EXPECT_FALSE(ZarrStores::Instance().Probe(file.string())->is_zarr);
    EXPECT_FALSE(ZarrStores::Instance().Probe((_scratch / "missing.zarr").string())->is_zarr);
}

TEST_F(ZarrStoresTest, AProbeIsKeptAndSharedByEveryoneWhoAsks) {
    ZarrStores stores(4, std::chrono::seconds(30));
    const auto store = AStore().string();

    const auto first = stores.Probe(store);
    EXPECT_EQ(stores.Probe(store), first);
    // The same path spelled differently
    EXPECT_EQ(stores.Probe(store + "/"), first);

    stores.Clear();
    EXPECT_NE(stores.Probe(store), first);
}

// A store whose directory timestamp changed is opened again
TEST_F(ZarrStoresTest, AChangedDirectoryIsProbedAgain) {
    ZarrStores stores(4, std::chrono::seconds(30));
    const auto store = AStore();

    const auto first = stores.Probe(store.string());
    const auto probed_time = fs::last_write_time(store);
    fs::create_directory(store / "NEW_VARIABLE");
    // Move the timestamp one second ahead, as if someone edited the store after the probe.
    // We set it by hand because a Linux file system stamps a directory with a coarse clock that moves only
    // every few milliseconds. A directory changed right after it was made can keep its old timestamp.
    fs::last_write_time(store, probed_time + std::chrono::seconds(1));
    const auto second = stores.Probe(store.string());
    EXPECT_NE(second, first);
    EXPECT_EQ(stores.Probe(store.string()), second);
}

TEST_F(ZarrStoresTest, AProbeIsKeptOnlyForTheTtl) {
    ZarrStores stores(4, std::chrono::seconds(0));
    const auto store = AStore().string();

    const auto first = stores.Probe(store);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    EXPECT_NE(stores.Probe(store), first);
}

// A probe does not hold the backend's handle to the shared context
TEST_F(ZarrStoresTest, AProbeDoesNotHoldTheSharedContext) {
    const auto probe = ZarrStores::Instance().Probe(AStore().string());
    ASSERT_TRUE(probe->dataset.has_value());
    std::weak_ptr<const carta::zarr::Context> context = GetZarrContext();
    EXPECT_TRUE(context.expired());
}

TEST_F(ZarrStoresTest, AnImageHoldsTheSharedContextUntilItCloses) {
    auto image = std::make_unique<CartaZarrImage>(AStore().string());
    std::weak_ptr<const carta::zarr::Context> context = GetZarrContext();
    EXPECT_FALSE(context.expired());
    image.reset();
    EXPECT_TRUE(context.expired());
}

TEST_F(ZarrStoresTest, AnImageForFileInfoDoesNotUseTheSharedContext) {
    auto image = std::make_unique<CartaZarrImage>(AStore().string(), "", ZarrUse::file_info);
    EXPECT_EQ(image->shape().size(), 4);
    std::weak_ptr<const carta::zarr::Context> context = GetZarrContext();
    EXPECT_TRUE(context.expired());
}

TEST_F(ZarrStoresTest, FileInfoForEachImageDoesNotUseTheSharedContext) {
    const auto store = AStoreOfTwoImages("two.zarr");
    auto loader = std::make_shared<ZarrLoader>(store.string(), ZarrUse::file_info);
    std::shared_ptr<FileLoader> file_loader = loader;
    FileExtInfoLoader ext_info_loader(file_loader);
    for (const auto* id : {"SKY", "POINT_SPREAD_FUNCTION"}) {
        CARTA::FileInfoExtended extended_info;
        std::string message;
        EXPECT_TRUE(ext_info_loader.FillFileExtInfo(extended_info, store.filename().string(), id, message)) << id << ": " << message;
    }
    std::weak_ptr<const carta::zarr::Context> context = GetZarrContext();
    EXPECT_TRUE(context.expired());
}

TEST_F(ZarrStoresTest, TwoImagesShareTheContextUntilBothClose) {
    auto first = std::make_unique<CartaZarrImage>(AStore("a.zarr").string());
    std::weak_ptr<const carta::zarr::Context> context = GetZarrContext();
    auto second = std::make_unique<CartaZarrImage>(AStore("b.zarr").string());
    EXPECT_EQ(GetZarrContext(), context.lock());

    first.reset();
    EXPECT_FALSE(context.expired());
    second.reset();
    EXPECT_TRUE(context.expired());
}

TEST_F(ZarrStoresTest, AClonedImageKeepsTheContext) {
    auto image = std::make_unique<CartaZarrImage>(AStore().string());
    std::unique_ptr<casacore::ImageInterface<float>> clone(image->cloneII());
    std::weak_ptr<const carta::zarr::Context> context = GetZarrContext();

    image.reset();
    EXPECT_FALSE(context.expired());
    clone.reset();
    EXPECT_TRUE(context.expired());
}

TEST_F(ZarrStoresTest, TheLeastRecentlyUsedProbeIsForgotten) {
    ZarrStores stores(2, std::chrono::seconds(30));
    const auto a = AStore("a.zarr").string();
    const auto b = AStore("b.zarr").string();
    const auto c = AStore("c.zarr").string();

    const auto first_a = stores.Probe(a);
    const auto first_b = stores.Probe(b);
    // Asking about a makes b the oldest.
    EXPECT_EQ(stores.Probe(a), first_a);
    stores.Probe(c);

    EXPECT_EQ(stores.Probe(a), first_a);
    EXPECT_NE(stores.Probe(b), first_b);
}

// A file type is sent as its number, so existing numbers keep their meaning
TEST(FileTypeNumbers, ANumberKeepsTheTypeItWasGiven) {
    EXPECT_EQ(static_cast<int>(CARTA::FileType::MIRIAD), 5);
    EXPECT_EQ(static_cast<int>(CARTA::FileType::UNKNOWN), 6);
    EXPECT_EQ(static_cast<int>(CARTA::FileType::ZARR), 7);
}

// Listing, selecting and opening a store measure its size once
TEST_F(ZarrStoresTest, ASizeIsMeasuredOnceForAProbe) {
    const auto store = AStore();
    CARTA::FileInfo file_info;
    FileInfoLoader loader(store.string());
    EXPECT_TRUE(loader.FillFileInfo(file_info));
    EXPECT_EQ(file_info.type(), CARTA::FileType::ZARR);
    ASSERT_EQ(file_info.hdu_list_size(), 1);
    EXPECT_EQ(file_info.hdu_list(0), "SKY");
    const int64_t first = file_info.size();
    EXPECT_GT(first, 0);

    // The directory timestamp does not change when a chunk grows, so the kept record is still used.
    // The file info therefore shows the size measured before the chunk grew.
    GrowAChunk(store, 4096);
    EXPECT_EQ(FileInfoSize(store), first);

    ForgetEverything();
    EXPECT_EQ(FileInfoSize(store), first + 4096);
}

TEST_F(ZarrStoresTest, AMalformedStoreIsNotMeasured) {
    EXPECT_EQ(FileInfoSize(AMalformedStore()), 0);
}

namespace {

// A descriptor with the given axes in the given order, and every coordinate CARTA needs
carta::zarr::ImageDescriptor Described(const std::vector<std::pair<AxisRole, std::uint64_t>>& axes) {
    carta::zarr::ImageDescriptor descriptor;
    const auto name_of = [](AxisRole role) -> std::string {
        switch (role) {
            case AxisRole::spatial_x:
                return "l";
            case AxisRole::spatial_y:
                return "m";
            case AxisRole::spectral:
                return "frequency";
            case AxisRole::polarization:
                return "polarization";
            case AxisRole::time:
                return "time";
            default:
                return "other";
        }
    };
    for (const auto& [role, length] : axes) {
        carta::zarr::AxisDescriptor axis;
        axis.role = role;
        axis.length = length;
        axis.name = name_of(role);
        descriptor.axes.push_back(axis);
    }
    descriptor.direction.emplace();
    descriptor.direction->increment = {-1.0e-4, 1.0e-4};
    descriptor.spectral.emplace();
    descriptor.polarization.emplace();
    return descriptor;
}

// The XRADIO order, with all lengths different
carta::zarr::ImageDescriptor XradioOrder(std::uint64_t times = 1) {
    return Described({{AxisRole::spatial_x, 4}, {AxisRole::spatial_y, 5}, {AxisRole::spectral, 3}, {AxisRole::polarization, 2},
        {AxisRole::time, times}});
}

// An image of the aperture plane: u and v play the spatial roles, and an aperture coordinate replaces the direction
carta::zarr::ImageDescriptor Aperture() {
    auto descriptor = XradioOrder();
    descriptor.axes[0].name = "u";
    descriptor.axes[1].name = "v";
    descriptor.direction.reset();
    descriptor.aperture.emplace();
    descriptor.aperture->increment = {-11459.2, 14323.9};
    return descriptor;
}

// The same image with its axes in another order
carta::zarr::ImageDescriptor Shuffled() {
    return Described(
        {{AxisRole::time, 1}, {AxisRole::polarization, 2}, {AxisRole::spectral, 3}, {AxisRole::spatial_y, 5}, {AxisRole::spatial_x, 4}});
}

} // namespace

TEST(CartaShape, AnImageInTheProfilesOrderIsShapedAsCartaExpects) {
    std::string reason;
    const auto shape = CartaShape(XradioOrder(), reason);
    ASSERT_TRUE(shape.has_value()) << reason;
    EXPECT_EQ(*shape, casacore::IPosition(4, 4, 5, 3, 2));
}

// Reads come back in the image's logical order, so another order would put the pixels in the wrong place
TEST(CartaShape, AnotherOrderIsNotDisplayed) {
    std::string reason;
    EXPECT_FALSE(CartaShape(Shuffled(), reason).has_value());
    EXPECT_NE(reason.find("time, polarization, frequency, m, l"), std::string::npos) << reason;
}

TEST(CartaShape, MoreThanOneTimeIsNotDisplayed) {
    std::string reason;
    EXPECT_FALSE(CartaShape(XradioOrder(2), reason).has_value());
    EXPECT_NE(reason.find("singleton time axis"), std::string::npos) << reason;
}

TEST(CartaShape, AnImageWithoutOneOfCartasFourAxesIsNotDisplayed) {
    std::string reason;
    const auto no_polarization =
        Described({{AxisRole::spatial_x, 4}, {AxisRole::spatial_y, 5}, {AxisRole::spectral, 3}, {AxisRole::time, 1}});
    EXPECT_FALSE(CartaShape(no_polarization, reason).has_value());
    EXPECT_FALSE(reason.empty());
}

TEST(CartaShape, AnAxisCartaHasNoPlaceForIsNotDisplayed) {
    std::string reason;
    auto descriptor = XradioOrder();
    carta::zarr::AxisDescriptor extra;
    extra.name = "beam";
    extra.role = AxisRole::other;
    extra.length = 1;
    descriptor.axes.push_back(extra);
    EXPECT_FALSE(CartaShape(descriptor, reason).has_value());
    EXPECT_NE(reason.find("beam"), std::string::npos) << "the reason should name the axis: " << reason;
}

TEST(CartaShape, AMissingCoordinateIsNotDisplayed) {
    for (const auto drop : {0, 1, 2}) {
        auto descriptor = XradioOrder();
        if (drop == 0) {
            descriptor.direction.reset();
        } else if (drop == 1) {
            descriptor.spectral.reset();
        } else {
            descriptor.polarization.reset();
        }
        std::string reason;
        EXPECT_FALSE(CartaShape(descriptor, reason).has_value()) << "coordinate " << drop;
        EXPECT_NE(reason.find("coordinate descriptor"), std::string::npos) << reason;
    }
}

TEST(CartaShape, AnAxisLongerThanCartaCountsIsNotDisplayed) {
    std::string reason;
    auto descriptor = XradioOrder();
    descriptor.axes[0].length = std::uint64_t{1} << 32;
    EXPECT_FALSE(CartaShape(descriptor, reason).has_value());
    EXPECT_NE(reason.find("too large"), std::string::npos) << reason;
}

// An empty axis is refused from the axes alone, so that the file list does not offer the image
TEST(CartaShape, AnEmptyAxisIsNotDisplayed) {
    std::string reason;
    auto descriptor = XradioOrder();
    descriptor.axes[2].length = 0;
    descriptor.spectral.reset();
    EXPECT_FALSE(CartaShape(descriptor.axes, reason).has_value());
    EXPECT_NE(reason.find("empty axis"), std::string::npos) << reason;
}

// A spatial axis one pixel across has no pixel scale, and is refused from the axes alone
TEST(CartaShape, ASpatialAxisOfOnePixelIsNotDisplayed) {
    for (const std::size_t spatial : {0u, 1u}) {
        auto descriptor = XradioOrder();
        descriptor.axes[spatial].length = 1;
        std::string from_axes;
        std::string from_descriptor;
        EXPECT_FALSE(CartaShape(descriptor.axes, from_axes).has_value()) << descriptor.axes[spatial].name;
        EXPECT_FALSE(CartaShape(descriptor, from_descriptor).has_value()) << descriptor.axes[spatial].name;
        EXPECT_NE(from_axes.find("one pixel"), std::string::npos) << from_axes;
        EXPECT_NE(from_axes.find(descriptor.axes[spatial].name), std::string::npos) << from_axes;
        EXPECT_EQ(from_axes, from_descriptor);
    }
}

TEST(CartaShape, AnApertureImageIsDisplayed) {
    std::string reason;
    const auto shape = CartaShape(Aperture(), reason);
    ASSERT_TRUE(shape.has_value()) << reason;
    EXPECT_EQ(*shape, casacore::IPosition(4, 4, 5, 3, 2));
}

TEST(CartaShape, AnApertureAxisWithNoIncrementIsNotDisplayed) {
    for (const std::size_t axis : {0u, 1u}) {
        auto descriptor = Aperture();
        descriptor.aperture->increment[axis] = 0.0;
        std::string reason;
        EXPECT_FALSE(CartaShape(descriptor, reason).has_value()) << axis;
        EXPECT_NE(reason.find("aperture axis with no increment"), std::string::npos) << reason;
    }
}

// Equal direction cosines leave no increment, which only the descriptor shows
TEST(CartaShape, ADirectionAxisWithNoIncrementIsNotDisplayed) {
    for (const std::size_t axis : {0u, 1u}) {
        auto descriptor = XradioOrder();
        descriptor.direction->increment[axis] = 0.0;
        std::string reason;
        EXPECT_FALSE(CartaShape(descriptor, reason).has_value()) << axis;
        EXPECT_NE(reason.find("no increment"), std::string::npos) << reason;
    }
}

// The listing's axes and the opened image's descriptor give the same answer
TEST(CartaShape, TheAxesAloneAnswerAsTheDescriptorDoes) {
    for (const auto& descriptor : {XradioOrder(), Shuffled(), XradioOrder(2)}) {
        std::string from_axes;
        std::string from_descriptor;
        const auto listed = CartaShape(descriptor.axes, from_axes);
        const auto opened = CartaShape(descriptor, from_descriptor);
        ASSERT_EQ(listed.has_value(), opened.has_value()) << from_axes << " / " << from_descriptor;
        EXPECT_EQ(from_axes, from_descriptor);
        if (listed) {
            EXPECT_EQ(*listed, *opened);
        }
    }
}

namespace {

carta::zarr::ImageEntry Listed(std::string id, bool openable, std::vector<carta::zarr::AxisDescriptor> axes, std::string diagnostic = {}) {
    carta::zarr::ImageEntry entry;
    entry.id = std::move(id);
    entry.openable = openable;
    entry.axes = std::move(axes);
    if (!diagnostic.empty()) {
        carta::zarr::Diagnostic said;
        said.message = std::move(diagnostic);
        entry.diagnostics.push_back(std::move(said));
    }
    return entry;
}

} // namespace

// The offer keeps the library's order and leaves out images either side refuses
TEST(ZarrOffer, TheOfferedImagesAreTheOnesCartaDisplaysInTheLibrarysOrder) {
    carta::zarr::DatasetDescriptor dataset;
    dataset.images = {Listed("APERTURE", false, {}, "an aperture-plane image is not opened"),
        Listed("TWO_TIMES", true, XradioOrder(2).axes), Listed("SKY", true, XradioOrder().axes), Listed("MODEL", true, XradioOrder().axes)};

    const auto offer = OfferedImages(dataset);
    EXPECT_EQ(offer.ids, (std::vector<std::string>{"SKY", "MODEL"}));
    ASSERT_EQ(offer.refused.size(), 2u);
    EXPECT_EQ(offer.refused[0].id, "APERTURE");
    EXPECT_EQ(offer.refused[0].reason, "an aperture-plane image is not opened");
    EXPECT_EQ(offer.refused[1].id, "TWO_TIMES");
    EXPECT_NE(offer.refused[1].reason.find("singleton time axis"), std::string::npos) << offer.refused[1].reason;
    EXPECT_TRUE(offer.why_not_openable.empty()) << "something is offered";
}

// When nothing is offered, CARTA's reason comes first
TEST(ZarrOffer, NothingOfferedSaysCartasReasonBeforeTheLibrarys) {
    carta::zarr::DatasetDescriptor dataset;
    dataset.images = {
        Listed("APERTURE", false, {}, "an aperture-plane image is not opened"), Listed("TWO_TIMES", true, XradioOrder(2).axes)};
    const auto offer = OfferedImages(dataset);
    EXPECT_TRUE(offer.ids.empty());
    EXPECT_NE(offer.why_not_openable.find("singleton time axis"), std::string::npos) << offer.why_not_openable;
}

// With only carta-zarr's refusals, its reason is given
TEST(ZarrOffer, NothingOfferedByTheLibrarySaysTheLibrarysReason) {
    carta::zarr::DatasetDescriptor dataset;
    dataset.images = {Listed("APERTURE", false, {}, "an aperture-plane image is not opened")};
    EXPECT_EQ(OfferedImages(dataset).why_not_openable, "an aperture-plane image is not opened");

    EXPECT_EQ(OfferedImages(carta::zarr::DatasetDescriptor{}).why_not_openable, "XRADIO dataset contains no image variables");
}
