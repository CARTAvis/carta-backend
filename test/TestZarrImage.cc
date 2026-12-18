/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include <casacore/coordinates/Coordinates/ObsInfo.h>
#include <casacore/coordinates/Coordinates/SpectralCoordinate.h>
#include <casacore/images/Images/ImageInfo.h>
#include <casacore/measures/Measures/MPosition.h>
#include <spdlog/fmt/fmt.h>
#include <nlohmann/json.hpp>

#include "CommonTestUtilities.h"
#include "FileList/FileExtInfoLoader.h"
#include "FileList/FileInfoLoader.h"
#include "ImageData/FileLoader.h"
#include "ImageData/Zarr/CartaZarrImage.h"
#include "ImageData/Zarr/ZarrStores.h"

using namespace carta;

namespace {

const std::filesystem::path kZarrFixture{ZARR_PIXEL_FIXTURE};

constexpr int kWidth = 4;
constexpr int kHeight = 5;
constexpr int kDepth = 2;
constexpr int kStokes = 3;

class ZarrImageTest : public ::testing::Test {
protected:
    void SetUp() override {
        if (!std::filesystem::exists(kZarrFixture)) {
            GTEST_SKIP() << "carta-zarr pixel fixture not found at " << kZarrFixture;
        }
    }

    void TearDown() override {
        ZarrStores::Instance().Clear();
    }
};

// The image a file loader opens from `store`, or null if it opens none
FileLoader::ImageRef ImageThroughLoader(const std::filesystem::path& store) {
    auto loader = FileLoader::GetLoader(store.string());
    if (!loader) {
        return nullptr;
    }
    loader->OpenFile("");
    return loader->GetImage();
}

// A copy of the pixel fixture whose SKY metadata is rewritten by `edit`.
std::filesystem::path EditedFixture(const std::string& name, const std::function<std::string(const std::string&)>& edit) {
    const auto copy = TestRoot() / "data" / "generated" / name;
    std::filesystem::remove_all(copy);
    std::filesystem::copy(kZarrFixture, copy, std::filesystem::copy_options::recursive);
    const auto metadata = copy / "SKY" / "zarr.json";
    std::stringstream text;
    text << std::ifstream(metadata).rdbuf();
    std::ofstream(metadata, std::ios::trunc) << edit(text.str());
    return copy;
}

// The extended file info of `store`'s SKY image
CARTA::FileInfoExtended ExtendedInfo(const std::filesystem::path& store) {
    ZarrStores::Instance().Clear();
    auto loader = FileLoader::GetLoader(store.string());
    CARTA::FileInfoExtended extended_info;
    std::string message;
    EXPECT_TRUE(FileExtInfoLoader(loader).FillFileExtInfo(extended_info, store.filename().string(), "SKY", message)) << message;
    return extended_info;
}

// The computed entry `name` of the file info of `store`'s SKY image
CARTA::HeaderEntry ComputedEntry(const std::filesystem::path& store, const std::string& name) {
    const auto extended_info = ExtendedInfo(store);
    for (const auto& entry : extended_info.computed_entries()) {
        if (entry.name() == name) {
            return entry;
        }
    }
    ADD_FAILURE() << "no computed entry " << name;
    return {};
}

// A copy of the pixel fixture with a velocity coordinate of `doppler_type`, next to the frequency
std::filesystem::path VelocityFixture(const std::string& doppler_type) {
    const auto copy = TestRoot() / "data" / "generated" / (doppler_type + ".zarr");
    std::filesystem::remove_all(copy);
    std::filesystem::copy(kZarrFixture, copy, std::filesystem::copy_options::recursive);
    std::filesystem::copy(copy / "frequency", copy / "velocity", std::filesystem::copy_options::recursive);
    const auto metadata = copy / "velocity" / "zarr.json";
    std::stringstream text;
    text << std::ifstream(metadata).rdbuf();
    auto velocity = nlohmann::json::parse(text.str());
    velocity["attributes"] = {{"type", "doppler"}, {"units", "m/s"}, {"doppler_type", doppler_type}};
    std::ofstream(metadata, std::ios::trunc) << velocity.dump();
    return copy;
}

std::vector<std::string> ListedImages(const std::filesystem::path& store) {
    ZarrStores::Instance().Clear();
    CARTA::FileInfo file_info;
    FileInfoLoader(store.string(), CARTA::FileType::ZARR).FillFileInfo(file_info);
    return {file_info.hdu_list().begin(), file_info.hdu_list().end()};
}

} // namespace

TEST_F(ZarrImageTest, LoaderIsSelectedAndShapeIsCarta) {
    auto loader = FileLoader::GetLoader(kZarrFixture.string());
    ASSERT_NE(loader, nullptr);
    loader->OpenFile("");
    const auto shape = loader->GetShape();
    ASSERT_EQ(shape.size(), 4);
    EXPECT_EQ(shape(0), kWidth);
    EXPECT_EQ(shape(1), kHeight);
    EXPECT_EQ(shape(2), kDepth);
    EXPECT_EQ(shape(3), kStokes);
}

// The storage layout lists CARTA's four axes in CARTA's order, without the time axis.
// The fixture has one plane per chunk, and each chunk is two pixels in l by five pixels in m.
TEST_F(ZarrImageTest, TheStorageLayoutIsInCartasOrder) {
    CartaZarrImage image(kZarrFixture.string(), "SKY");
    const auto entries = image.GetStorageInfo();
    const auto chunk = std::find_if(entries.begin(), entries.end(), [](const StorageEntry& entry) { return entry.name == "Chunk shape"; });
    ASSERT_NE(chunk, entries.end());
    EXPECT_EQ(chunk->value, "[2, 5, 1, 1]");
    EXPECT_TRUE(chunk->is_shape);
}

TEST_F(ZarrImageTest, TelescopePositionIsCartesian) {
    auto image = ImageThroughLoader(kZarrFixture);
    ASSERT_NE(image, nullptr);

    const auto position = image->coordinates().obsInfo().telescopePosition();
    const auto value = position.getValue().getValue(); // meters, x y z
    ASSERT_EQ(value.size(), 3);
    // longitude 2.0 rad, latitude -0.5 rad, radius 6371000 m
    EXPECT_NEAR(value(0), -2326709.631, 1.0);
    EXPECT_NEAR(value(1), 5083953.295, 1.0);
    EXPECT_NEAR(value(2), -3054420.106, 1.0);
}

// A sky image's sub_type gives its image type, in the same way BTYPE gives a FITS image's type
TEST_F(ZarrImageTest, ASkyImagesSubTypeIsItsImageType) {
    const auto copy = EditedFixture("spectral_index.zarr", [](const std::string& text) {
        return std::regex_replace(text, std::regex(R"("type"\s*:\s*"sky")"), R"("type": "sky", "sub_type": "SpectralIndex")");
    });
    auto image = ImageThroughLoader(copy);
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(image->imageInfo().imageType(), casacore::ImageInfo::SpectralIndex);
}

// An image's unit is normalized in the same way FileLoader normalizes the unit of every image.
// XRADIO copies BUNIT without changing it, so a store can have a FITS spelling such as JY/BEAM. It becomes Jy/beam.
// A unit that casacore does not know is left out, and the image still opens.
TEST_F(ZarrImageTest, AUnitIsNormalizedAndAnUnknownOneLeftOut) {
    for (const auto& [written, read] : {std::pair<std::string, std::string>{"JY/BEAM", "Jy/beam"},
             std::pair<std::string, std::string>{"JY/PIXEL", "Jy/pixel"}, std::pair<std::string, std::string>{"wombats", ""}}) {
        // The same path each time, so that no probe of the last copy is kept
        ZarrStores::Instance().Clear();
        const auto copy = EditedFixture("unit.zarr", [&](const std::string& text) {
            return std::regex_replace(
                text, std::regex(R"("units"\s*:\s*"Jy/beam")"), "\"units\": \"" + written + "\"", std::regex_constants::format_first_only);
        });
        auto image = ImageThroughLoader(copy);
        ASSERT_NE(image, nullptr) << written;
        EXPECT_EQ(std::string(image->units().getName()), read) << written;
    }
}

TEST_F(ZarrImageTest, BeamsThatAgreeOnEveryPlaneBecomeOne) {
    const std::filesystem::path fixture{ZARR_XRADIO_UNIFORM_BEAM_FIXTURE};
    if (!std::filesystem::exists(fixture)) {
        GTEST_SKIP() << "uniform-beam fixture not found at " << fixture;
    }
    auto image = ImageThroughLoader(fixture);
    ASSERT_NE(image, nullptr);

    const auto& info = image->imageInfo();
    ASSERT_TRUE(info.hasBeam());
    EXPECT_FALSE(info.hasMultipleBeams()) << "every plane carries the same beam";
    ASSERT_TRUE(info.hasSingleBeam());

    const auto beam = info.restoringBeam();
    EXPECT_DOUBLE_EQ(beam.getMajor().getValue("rad"), 2.0e-5);
    EXPECT_DOUBLE_EQ(beam.getMinor().getValue("rad"), 1.0e-5);
    EXPECT_DOUBLE_EQ(beam.getPA().getValue("rad"), 0.1);
}

TEST_F(ZarrImageTest, BeamsThatDifferPerPlaneStayMany) {
    const std::filesystem::path fixture{ZARR_XRADIO_FIXTURE};
    if (!std::filesystem::exists(fixture)) {
        GTEST_SKIP() << "xradio fixture not found at " << fixture;
    }
    auto image = ImageThroughLoader(fixture);
    ASSERT_NE(image, nullptr);

    const auto& info = image->imageInfo();
    ASSERT_TRUE(info.hasBeam());
    EXPECT_TRUE(info.hasMultipleBeams()) << "the planes carry different beams";
    EXPECT_EQ(info.getBeamSet().nelements(), 6u); // three channels by two polarizations
}

// Every image in the file list is one a user can open.
TEST_F(ZarrImageTest, EveryListedImageOpens) {
    const std::filesystem::path fixture{ZARR_XRADIO_FIXTURE};
    if (!std::filesystem::exists(fixture)) {
        GTEST_SKIP() << "xradio fixture not found at " << fixture;
    }
    const auto listed = ListedImages(fixture);
    ASSERT_FALSE(listed.empty());
    for (const auto& id : listed) {
        EXPECT_NO_THROW(CartaZarrImage(fixture.string(), id)) << id << " was listed";
    }
}

// XRADIO stores a flag as a Zarr bool and names it as its image's flag in the root's data_groups. The
// fixture was converted by XRADIO itself from two masked CASA images, so each image should be listed,
// open without a pixel-mask note, and find its own flag.
TEST_F(ZarrImageTest, EachImageFindsTheFlagXradioWroteForIt) {
    const std::filesystem::path fixture{ZARR_XRADIO_FLAGGED_FIXTURE};
    if (!std::filesystem::exists(fixture)) {
        GTEST_SKIP() << "xradio flagged fixture not found at " << fixture;
    }
    auto listed = ListedImages(fixture);
    std::sort(listed.begin(), listed.end());
    EXPECT_EQ(listed, (std::vector<std::string>{"SKY", "SKY_OTHER"}));

    const auto probe = ZarrStores::Instance().Probe(fixture.string());
    ASSERT_TRUE(probe->dataset) << probe->why_not_openable;
    for (const auto& [image_id, flag_id] : {std::pair{"SKY", "FLAG_SKY"}, std::pair{"SKY_OTHER", "FLAG_SKY_OTHER"}}) {
        const CartaZarrImage image(fixture.string(), image_id);
        for (const auto& note : image.Notes()) {
            EXPECT_EQ(note.brief.find("pixel_mask"), std::string::npos) << image_id << ": " << note.brief;
        }
        const auto opened = probe->dataset->OpenImage(image_id);
        ASSERT_TRUE(opened) << image_id << ": " << opened.error().message;
        EXPECT_EQ(opened.value().descriptor().pixel_mask_id, flag_id) << image_id;
    }
}

// CASA's ia.fft writes the aperture plane of an image, and XRADIO converts it with u and v in place of l and m.
// It is listed, opens with a linear coordinate named UU and VV where a sky image has its direction, and has
// file info.
TEST_F(ZarrImageTest, AnApertureImageOpensWithUuAndVv) {
    const std::filesystem::path fixture{ZARR_XRADIO_APERTURE_FIXTURE};
    if (!std::filesystem::exists(fixture)) {
        GTEST_SKIP() << "xradio aperture fixture not found at " << fixture;
    }
    EXPECT_EQ(ListedImages(fixture), (std::vector<std::string>{"APERTURE"}));

    const CartaZarrImage image(fixture.string(), "APERTURE");
    EXPECT_EQ(image.shape(), casacore::IPosition(4, 5, 4, 2, 3));
    const auto& coordinates = image.coordinates();
    EXPECT_FALSE(coordinates.hasDirectionCoordinate());
    ASSERT_TRUE(coordinates.hasLinearCoordinate());
    const auto names = coordinates.linearCoordinate(coordinates.findCoordinate(casacore::Coordinate::LINEAR)).worldAxisNames();
    EXPECT_EQ(names[0], "UU");
    EXPECT_EQ(names[1], "VV");
    EXPECT_TRUE(image.imageInfo().restoringBeam().isNull()) << "the aperture plane has no beam";

    auto loader = FileLoader::GetLoader(fixture.string());
    ASSERT_NE(loader, nullptr);
    CARTA::FileInfoExtended extended_info;
    std::string message;
    EXPECT_TRUE(FileExtInfoLoader(loader).FillFileExtInfo(extended_info, fixture.filename().string(), "APERTURE", message)) << message;
    EXPECT_EQ(extended_info.width(), 5);
    EXPECT_EQ(extended_info.height(), 4);
}

// A user keyword of the store is a card of the header that the file info shows
TEST_F(ZarrImageTest, AUserKeywordIsAHeaderCard) {
    const std::filesystem::path fixture{ZARR_XRADIO_FIXTURE};
    if (!std::filesystem::exists(fixture)) {
        GTEST_SKIP() << "xradio fixture not found at " << fixture;
    }
    auto loader = FileLoader::GetLoader(fixture.string());
    ASSERT_NE(loader, nullptr);
    CARTA::FileInfoExtended extended_info;
    std::string message;
    ASSERT_TRUE(FileExtInfoLoader(loader).FillFileExtInfo(extended_info, fixture.filename().string(), "SKY", message)) << message;
    const auto& entries = extended_info.header_entries();
    const auto exposure = std::find_if(entries.begin(), entries.end(), [](const auto& entry) { return entry.name() == "EXPOSURE"; });
    ASSERT_NE(exposure, entries.end()) << "the user keyword exposure is not in the header";
    EXPECT_DOUBLE_EQ(exposure->numeric_value(), 12.5);
}

// A user keyword with the name of a card that casacore writes from the image, such as BMAJ from the beam, is
// left out. A user keyword with another name stays.
TEST_F(ZarrImageTest, AUserKeywordDoesNotRepeatACardOfTheImage) {
    const std::filesystem::path source{std::string(ZARR_XRADIO_FIXTURE) + "/../uniform_beam"};
    if (!std::filesystem::exists(source)) {
        GTEST_SKIP() << "xradio fixture not found at " << source;
    }
    const auto copy = TestRoot() / "data" / "generated" / "user_bmaj.zarr";
    std::filesystem::remove_all(copy);
    std::filesystem::copy(source, copy, std::filesystem::copy_options::recursive);
    for (const auto& metadata : {copy / "zarr.json", copy / "SKY" / "zarr.json"}) {
        std::stringstream text;
        text << std::ifstream(metadata).rdbuf();
        std::ofstream(metadata, std::ios::trunc) << std::regex_replace(
            text.str(), std::regex(R"("user": \{)"), R"("user": {"BMAJ": 1.0, "TELESCOP": "user scope", "FIELD": "user field", )");
    }

    auto loader = FileLoader::GetLoader(copy.string());
    ASSERT_NE(loader, nullptr);
    CARTA::FileInfoExtended extended_info;
    std::string message;
    ASSERT_TRUE(FileExtInfoLoader(loader).FillFileExtInfo(extended_info, copy.filename().string(), "SKY", message)) << message;
    std::map<std::string, std::vector<std::string>> values;
    for (const auto& entry : extended_info.header_entries()) {
        values[entry.name()].push_back(entry.value());
    }
    ASSERT_EQ(values["BMAJ"].size(), 1);
    EXPECT_NE(values["BMAJ"][0], "1.000000000000E+00") << "BMAJ is the beam's";
    EXPECT_EQ(values["TELESCOP"], std::vector<std::string>{"Test scope"});
    EXPECT_EQ(values["FIELD"], std::vector<std::string>{"user field"});
    std::filesystem::remove_all(copy);
}

// The data type is the stored one when casacore has no type for it: float16 is not shown as float
TEST_F(ZarrImageTest, TheDataTypeIsTheStoredOneWhenCasacoreHasNone) {
    const std::filesystem::path source{std::string(ZARR_XRADIO_FIXTURE) + "/../uniform_beam"};
    if (!std::filesystem::exists(source)) {
        GTEST_SKIP() << "xradio fixture not found at " << source;
    }
    for (const auto& [stored, shown] : std::vector<std::pair<std::string, std::string>>{
             {"float16", "float16"}, {"uint64", "uInt64"}, {"float32", "float"}, {"int16", "Short"}}) {
        const auto copy = TestRoot() / "data" / "generated" / (stored + ".zarr");
        std::filesystem::remove_all(copy);
        std::filesystem::copy(source, copy, std::filesystem::copy_options::recursive);
        for (const auto& metadata : {copy / "zarr.json", copy / "SKY" / "zarr.json"}) {
            std::stringstream text;
            text << std::ifstream(metadata).rdbuf();
            auto json = nlohmann::json::parse(text.str());
            auto& sky = json.contains("consolidated_metadata") ? json["consolidated_metadata"]["metadata"]["SKY"] : json;
            sky["data_type"] = stored;
            if (stored == "uint64" || stored == "int16") {
                sky["fill_value"] = 0;
            }
            std::ofstream(metadata, std::ios::trunc) << json.dump();
        }
        EXPECT_EQ(ComputedEntry(copy, "Data type").value(), shown) << stored;
        std::filesystem::remove_all(copy);
    }
}

// A store in the heliocentric frame opens, in the barycentric frame, and the file info says so
TEST_F(ZarrImageTest, AHeliocentricImageOpensInTheBarycentricFrame) {
    const auto copy = TestRoot() / "data" / "generated" / "heliocentric.zarr";
    std::filesystem::remove_all(copy);
    std::filesystem::copy(kZarrFixture, copy, std::filesystem::copy_options::recursive);
    const auto metadata = copy / "frequency" / "zarr.json";
    std::stringstream text;
    text << std::ifstream(metadata).rdbuf();
    std::ofstream(metadata, std::ios::trunc) << std::regex_replace(text.str(), std::regex(R"("frame": "LSRK")"), R"("frame": "HELIOCEN")");

    const auto entry = ComputedEntry(copy, "Spectral frame");
    EXPECT_EQ(entry.value(), "BARY");
    EXPECT_EQ(entry.comment(), "HELIOCEN read as BARY");
    std::filesystem::remove_all(copy);
}

// The velocity range of an image with optical velocities uses the optical formula, as its velocity
// definition says
TEST_F(ZarrImageTest, AnOpticalVelocityRangeIsOptical) {
    const auto copy = VelocityFixture("optical");
    auto image = ImageThroughLoader(copy);
    ASSERT_NE(image, nullptr);
    auto spectral = image->coordinates().spectralCoordinate();
    ASSERT_EQ(spectral.velocityDoppler(), casacore::MDoppler::Z);
    double first = 0.0;
    double last = 0.0;
    ASSERT_TRUE(spectral.pixelToVelocity(first, 0.0));
    ASSERT_TRUE(spectral.pixelToVelocity(last, kDepth - 1.0));

    const auto extended_info = ExtendedInfo(copy);
    std::map<std::string, std::string> computed;
    for (const auto& entry : extended_info.computed_entries()) {
        computed[entry.name()] = entry.value();
    }
    EXPECT_EQ(computed["Velocity definition"], "OPTICAL");
    EXPECT_EQ(computed["Velocity range"], fmt::format("[{:.4f}, {:.4f}] (km/s)", first, last));

    // The header's velocity cards are optical too. ALTRPIX is the first channel.
    std::map<std::string, double> cards;
    for (const auto& entry : extended_info.header_entries()) {
        cards[entry.name()] = entry.numeric_value();
    }
    ASSERT_EQ(cards.count("VELREF"), 1);
    ASSERT_EQ(cards.count("ALTRVAL"), 1);
    ASSERT_EQ(cards.count("ALTRPIX"), 1);
    EXPECT_LT(cards["VELREF"], 256) << "VELREF above 256 is a radio velocity";
    EXPECT_EQ(cards["ALTRPIX"], 1.0);
    EXPECT_NEAR(cards["ALTRVAL"], first * 1000.0, 1e-6 * std::fabs(first * 1000.0));
    std::filesystem::remove_all(copy);
}

// RATIO and GAMMA are not velocities, so the file info has no velocity range. It keeps the frequency range.
// The relativistic definition is a velocity.
TEST_F(ZarrImageTest, RatioAndGammaHaveNoVelocityRange) {
    for (const auto& [doppler_type, has_velocity] :
        std::vector<std::pair<std::string, bool>>{{"ratio", false}, {"gamma", false}, {"true", true}}) {
        const auto copy = VelocityFixture(doppler_type);
        std::set<std::string> names;
        const auto extended_info = ExtendedInfo(copy);
        for (const auto& entry : extended_info.computed_entries()) {
            names.insert(entry.name());
        }
        EXPECT_EQ(names.count("Frequency range"), 1) << doppler_type;
        EXPECT_EQ(names.count("Velocity range"), has_velocity ? 1 : 0) << doppler_type;
        std::filesystem::remove_all(copy);
    }
}

// XRADIO writes casacore's unset pointing center (0,0) from a CASA image, and the header shows none
TEST_F(ZarrImageTest, AnUnsetPointingCenterIsNotAHeaderCard) {
    const std::filesystem::path fixture{ZARR_XRADIO_FLAGGED_FIXTURE};
    if (!std::filesystem::exists(fixture)) {
        GTEST_SKIP() << "xradio flagged fixture not found at " << fixture;
    }
    auto loader = FileLoader::GetLoader(fixture.string());
    ASSERT_NE(loader, nullptr);
    CARTA::FileInfoExtended extended_info;
    std::string message;
    ASSERT_TRUE(FileExtInfoLoader(loader).FillFileExtInfo(extended_info, fixture.filename().string(), "SKY", message)) << message;
    const auto& entries = extended_info.header_entries();
    EXPECT_TRUE(std::none_of(entries.begin(), entries.end(), [](const auto& entry) { return entry.name() == "OBSRA"; }));
}

// The library opens every image of a dataset with two times, but CARTA displays one time, so none is
// offered, and opening one anyway says why.
TEST_F(ZarrImageTest, ADatasetWithTwoTimesListsNoImage) {
    const std::filesystem::path fixture{ZARR_XRADIO_TIME_AXIS_FIXTURE};
    if (!std::filesystem::exists(fixture)) {
        GTEST_SKIP() << "xradio time-axis fixture not found at " << fixture;
    }
    EXPECT_TRUE(ListedImages(fixture).empty()) << "an image CARTA cannot open should not be offered";

    CARTA::FileInfo file_info;
    FileInfoLoader loader(fixture.string());
    EXPECT_FALSE(loader.FillFileInfo(file_info));
    EXPECT_NE(loader.Message().find("singleton time axis"), std::string::npos) << loader.Message();

    try {
        CartaZarrImage image(fixture.string());
        ADD_FAILURE() << "an image with two times should not open";
    } catch (const casacore::AipsError& error) {
        EXPECT_NE(error.getMesg().find("singleton time axis"), std::string::npos) << error.getMesg();
    }
}
