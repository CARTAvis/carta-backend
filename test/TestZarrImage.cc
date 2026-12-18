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
#include <limits>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <casacore/coordinates/Coordinates/ObsInfo.h>
#include <casacore/coordinates/Coordinates/SpectralCoordinate.h>
#include <casacore/images/Images/ImageInfo.h>
#include <casacore/images/Images/SubImage.h>
#include <casacore/lattices/LRegions/LCBox.h>
#include <casacore/lattices/Lattices/LatticeConcat.h>
#include <casacore/measures/Measures/MPosition.h>
#include <spdlog/fmt/fmt.h>
#include <nlohmann/json.hpp>

#include "CommonTestUtilities.h"
#include "FileList/FileExtInfoLoader.h"
#include "FileList/FileInfoLoader.h"
#include "Frame/Frame.h"
#include "ImageData/FileLoader.h"
#include "ImageData/Zarr/CartaZarrImage.h"
#include "ImageData/Zarr/ZarrStores.h"
#include "ImageStats/StatsCalculator.h"

using namespace carta;

namespace {

const std::filesystem::path kZarrFixture{ZARR_PIXEL_FIXTURE};

constexpr int kWidth = 4;
constexpr int kHeight = 5;
constexpr int kDepth = 2;
constexpr int kStokes = 3;

// Each pixel value of the fixture encodes the pixel's position. A third of the pixels are flagged.
float ExpectedValue(int x, int y, int z, int stokes) {
    return static_cast<float>((z * 1000) + (stokes * 100) + (x * 10) + y);
}

// The chunk that the fixture leaves unwritten. Its pixels read as NaN.
bool InMissingChunk(int x, int z, int stokes) {
    return z == 1 && stokes == 2 && x >= 2;
}

bool ExpectedFlag(int x, int y) {
    return ((x + y) % 3) != 0;
}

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

TEST_F(ZarrImageTest, GetSliceReturnsCorrectPixels) {
    auto loader = FileLoader::GetLoader(kZarrFixture.string());
    ASSERT_NE(loader, nullptr);
    loader->OpenFile("");

    for (int stokes = 0; stokes < kStokes; ++stokes) {
        for (int z = 0; z < kDepth; ++z) {
            casacore::Slicer slicer(casacore::IPosition(4, 0, 0, z, stokes), casacore::IPosition(4, kWidth, kHeight, 1, 1));
            casacore::Array<float> data(slicer.length());
            ASSERT_TRUE(loader->GetSlice(data, StokesSlicer(StokesSource(), slicer))) << "z=" << z << " stokes=" << stokes;
            ASSERT_EQ(data.nelements(), kWidth * kHeight);

            for (int y = 0; y < kHeight; ++y) {
                for (int x = 0; x < kWidth; ++x) {
                    const float value = data(casacore::IPosition(4, x, y, 0, 0));
                    if (InMissingChunk(x, z, stokes) || !ExpectedFlag(x, y)) {
                        EXPECT_TRUE(std::isnan(value)) << "x=" << x << " y=" << y << " z=" << z << " stokes=" << stokes;
                    } else {
                        EXPECT_FLOAT_EQ(value, ExpectedValue(x, y, z, stokes))
                            << "x=" << x << " y=" << y << " z=" << z << " stokes=" << stokes;
                    }
                }
            }
        }
    }
}

TEST_F(ZarrImageTest, GetSliceHonorsASubRegion) {
    auto loader = FileLoader::GetLoader(kZarrFixture.string());
    ASSERT_NE(loader, nullptr);
    loader->OpenFile("");

    casacore::Slicer slicer(casacore::IPosition(4, 1, 2, 0, 1), casacore::IPosition(4, 2, 3, 1, 1));
    casacore::Array<float> data(slicer.length());
    ASSERT_TRUE(loader->GetSlice(data, StokesSlicer(StokesSource(), slicer)));
    ASSERT_EQ(data.nelements(), 6);

    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 2; ++x) {
            const float value = data(casacore::IPosition(4, x, y, 0, 0));
            if (!ExpectedFlag(x + 1, y + 2)) {
                EXPECT_TRUE(std::isnan(value));
            } else {
                EXPECT_FLOAT_EQ(value, ExpectedValue(x + 1, y + 2, 0, 1));
            }
        }
    }
}

// casacore sees a mask that is true where a pixel is finite. So a flagged or absent pixel is masked
// for every casacore consumer, even one that does not check for NaN.
TEST_F(ZarrImageTest, MaskMarksFlaggedPixels) {
    auto image = ImageThroughLoader(kZarrFixture);
    ASSERT_NE(image, nullptr);
    EXPECT_TRUE(image->isMasked());
    EXPECT_TRUE(image->hasPixelMask());

    casacore::Slicer slicer(casacore::IPosition(4, 0, 0, 0, 0), casacore::IPosition(4, kWidth, kHeight, 1, 1));
    casacore::Array<bool> mask(slicer.length());
    image->getMaskSlice(mask, slicer);
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            EXPECT_EQ(mask(casacore::IPosition(4, x, y, 0, 0)), ExpectedFlag(x, y)) << "x=" << x << " y=" << y;
        }
    }
}

// Seven of the plane's twenty pixels are flagged, so the statistics are over thirteen summing to 217.
// casacore's statistics exclude a NaN only when the image reports a mask.
TEST_F(ZarrImageTest, PlaneStatisticsExcludeFlaggedPixels) {
    auto image = ImageThroughLoader(kZarrFixture);
    ASSERT_NE(image, nullptr);

    const casacore::Slicer plane(casacore::IPosition(4, 0, 0, 0, 0), casacore::IPosition(4, kWidth, kHeight, 1, 1));
    casacore::SubImage<float> sub_image(*image, casacore::LCBox(plane, image->shape()), false);

    const std::vector<CARTA::StatsType> requested{
        CARTA::StatsType::NumPixels, CARTA::StatsType::Sum, CARTA::StatsType::Mean, CARTA::StatsType::Min, CARTA::StatsType::Max};
    std::map<CARTA::StatsType, std::vector<double>> stats;
    ASSERT_TRUE(CalcStatsValues(stats, requested, sub_image, false));

    EXPECT_DOUBLE_EQ(stats[CARTA::StatsType::NumPixels][0], 13.0);
    EXPECT_DOUBLE_EQ(stats[CARTA::StatsType::Sum][0], 217.0);
    EXPECT_NEAR(stats[CARTA::StatsType::Mean][0], 217.0 / 13.0, 1e-9);
    EXPECT_DOUBLE_EQ(stats[CARTA::StatsType::Min][0], 1.0);
    EXPECT_DOUBLE_EQ(stats[CARTA::StatsType::Max][0], 34.0);
}

// The mask kept from a pixel read agrees with one read on its own
TEST_F(ZarrImageTest, CachedMaskAgreesWithADirectMaskRead) {
    auto image = ImageThroughLoader(kZarrFixture);
    ASSERT_NE(image, nullptr);

    const casacore::Slicer slicer(casacore::IPosition(4, 0, 0, 1, 2), casacore::IPosition(4, kWidth, kHeight, 1, 1));
    casacore::Array<bool> direct(slicer.length());
    image->getMaskSlice(direct, slicer);

    casacore::Array<float> pixels(slicer.length());
    image->getSlice(pixels, slicer);
    casacore::Array<bool> cached(slicer.length());
    image->getMaskSlice(cached, slicer);

    EXPECT_TRUE(allEQ(direct, cached));
    // This plane holds the missing chunk, whose pixels are absent rather than flagged
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            EXPECT_EQ(cached(casacore::IPosition(4, x, y, 0, 0)), ExpectedFlag(x, y) && !InMissingChunk(x, 1, 2))
                << "x=" << x << " y=" << y;
        }
    }
}

// A pixel read keeps the section's mask for the mask read that follows. The mask read releases it.
TEST_F(ZarrImageTest, AKeptMaskIsReleasedOnceItIsRead) {
    CartaZarrImage image(kZarrFixture.string());
    const casacore::Slicer cube(casacore::IPosition(4, 0, 0, 0, 0), casacore::IPosition(4, kWidth, kHeight, 2, 1));
    casacore::Array<float> pixels;
    image.getSlice(pixels, cube);
    EXPECT_EQ(image.MaskCacheBytes(), static_cast<std::size_t>(kWidth * kHeight * 2));

    casacore::Array<bool> mask;
    image.getMaskSlice(mask, cube);
    EXPECT_EQ(image.MaskCacheBytes(), 0u);
    casacore::Array<bool> again;
    image.getMaskSlice(again, cube);
    EXPECT_TRUE(allEQ(mask, again));
}

// A strided section reads every other pixel. Its kept mask is not given to a section with the same start
// and length but a stride of 1.
TEST_F(ZarrImageTest, AStridedSectionKeepsItsOwnMask) {
    CartaZarrImage image(kZarrFixture.string());
    const casacore::Slicer strided(
        casacore::IPosition(4, 0, 0, 0, 0), casacore::IPosition(4, 2, 3, 1, 1), casacore::IPosition(4, 2, 2, 1, 1));
    casacore::Array<float> pixels;
    image.getSlice(pixels, strided);
    ASSERT_EQ(pixels.shape(), casacore::IPosition(4, 2, 3, 1, 1));
    for (int y = 0; y < 3; ++y) {
        for (int x = 0; x < 2; ++x) {
            const float value = pixels(casacore::IPosition(4, x, y, 0, 0));
            if (ExpectedFlag(2 * x, 2 * y)) {
                EXPECT_FLOAT_EQ(value, ExpectedValue(2 * x, 2 * y, 0, 0)) << "x=" << x << " y=" << y;
            } else {
                EXPECT_TRUE(std::isnan(value)) << "x=" << x << " y=" << y;
            }
        }
    }

    const casacore::Slicer unit(casacore::IPosition(4, 0, 0, 0, 0), casacore::IPosition(4, 2, 3, 1, 1));
    casacore::Array<bool> mask;
    image.getMaskSlice(mask, unit);
    EXPECT_EQ(image.MaskCacheBytes(), 6u) << "the strided section's mask was handed to another section";
    image.getMaskSlice(mask, strided);
    EXPECT_EQ(image.MaskCacheBytes(), 0u);
}

// A read into part of a larger array fills only that part. This holds for the pixels, and for a mask
// taken from the pixel read.
TEST_F(ZarrImageTest, AReadIntoPartOfALargerArrayFillsOnlyThatPart) {
    CartaZarrImage image(kZarrFixture.string());
    const casacore::Slicer plane(casacore::IPosition(4, 0, 0, 0, 0), casacore::IPosition(4, kWidth, kHeight, 1, 1));
    const casacore::IPosition inner_start(4, 1, 1, 0, 0);
    const casacore::IPosition inner_end(4, kWidth, kHeight, 0, 0);

    casacore::Array<float> pixels(casacore::IPosition(4, kWidth + 2, kHeight + 2, 1, 1), -1.0f);
    casacore::Array<float> pixel_window = pixels(inner_start, inner_end);
    image.getSlice(pixel_window, plane);
    casacore::Array<bool> mask(casacore::IPosition(4, kWidth + 2, kHeight + 2, 1, 1), false);
    casacore::Array<bool> mask_window = mask(inner_start, inner_end);
    image.getMaskSlice(mask_window, plane);
    EXPECT_EQ(image.MaskCacheBytes(), 0u) << "the mask was read again rather than handed back";

    for (int y = -1; y <= kHeight; ++y) {
        for (int x = -1; x <= kWidth; ++x) {
            const casacore::IPosition at(4, x + 1, y + 1, 0, 0);
            if (x < 0 || y < 0 || x == kWidth || y == kHeight) {
                EXPECT_FLOAT_EQ(pixels(at), -1.0f) << "x=" << x << " y=" << y;
                EXPECT_FALSE(mask(at)) << "x=" << x << " y=" << y;
            } else if (ExpectedFlag(x, y)) {
                EXPECT_FLOAT_EQ(pixels(at), ExpectedValue(x, y, 0, 0)) << "x=" << x << " y=" << y;
                EXPECT_TRUE(mask(at)) << "x=" << x << " y=" << y;
            } else {
                EXPECT_TRUE(std::isnan(pixels(at))) << "x=" << x << " y=" << y;
                EXPECT_FALSE(mask(at)) << "x=" << x << " y=" << y;
            }
        }
    }
}

// A loader reads a Zarr slice in one read, with flagged pixels as NaN. It does not ask for a mask,
// so no mask is kept.
TEST_F(ZarrImageTest, ALoaderReadKeepsNoMask) {
    auto loader = FileLoader::GetLoader(kZarrFixture.string());
    ASSERT_NE(loader, nullptr);
    loader->OpenFile("");
    const auto* image = dynamic_cast<const CartaZarrImage*>(loader->GetImage().get());
    ASSERT_NE(image, nullptr);

    const casacore::Slicer cube(casacore::IPosition(4, 0, 0, 0, 0), casacore::IPosition(4, kWidth, kHeight, kDepth, 1));
    casacore::Array<float> data(cube.length());
    ASSERT_TRUE(loader->GetSlice(data, StokesSlicer(StokesSource(), cube)));
    EXPECT_EQ(image->MaskCacheBytes(), 0u);
}

// A chunk that cannot be decoded makes its read fail with a casacore error. The rest of the image still reads.
TEST_F(ZarrImageTest, AChunkThatWillNotDecodeFailsOnlyItsRead) {
    const auto copy = EditedFixture("broken_chunk.zarr", [](const std::string& text) { return text; });
    const auto chunk = copy / "SKY" / "c" / "0" / "0" / "0" / "0" / "0";
    const auto size = std::filesystem::file_size(chunk);
    std::filesystem::resize_file(chunk, size / 2);

    CartaZarrImage image(copy.string());
    casacore::Array<float> pixels;
    const casacore::Slicer broken(casacore::IPosition(4, 0, 0, 0, 0), casacore::IPosition(4, kWidth, kHeight, 1, 1));
    try {
        image.getSlice(pixels, broken);
        ADD_FAILURE() << "a truncated chunk was read";
    } catch (const casacore::AipsError& error) {
        EXPECT_NE(error.getMesg().find("doGetSlice"), std::string::npos) << error.getMesg();
    }

    const casacore::Slicer whole(casacore::IPosition(4, 0, 0, 1, 0), casacore::IPosition(4, kWidth, kHeight, 1, 1));
    image.getSlice(pixels, whole);
    EXPECT_FLOAT_EQ(pixels(casacore::IPosition(4, 1, 0, 0, 0)), ExpectedValue(1, 0, 1, 0));
}

// An infinite pixel keeps its value, as in a FITS image, and a flagged pixel reads as NaN. The mask is false for both.
// This holds for the loader and for casacore's own reads of the image.
TEST_F(ZarrImageTest, AnInfinitePixelKeepsItsValueAndIsMasked) {
    // The first chunk written again uncompressed, with an infinity at two pixels that are not flagged
    const auto copy = EditedFixture("infinite_pixels.zarr", [](const std::string& text) {
        return std::regex_replace(text, std::regex(R"(,\s*\{\s*"name"\s*:\s*"zstd"\s*,\s*"configuration"\s*:\s*\{[^}]*\}\s*\})"), "");
    });
    const std::map<std::pair<int, int>, float> infinite{
        {{0, 1}, std::numeric_limits<float>::infinity()}, {{1, 0}, -std::numeric_limits<float>::infinity()}};
    std::vector<float> chunk;
    for (int x = 0; x < 2; ++x) {
        for (int y = 0; y < kHeight; ++y) {
            const auto found = infinite.find({x, y});
            chunk.push_back(found == infinite.end() ? ExpectedValue(x, y, 0, 0) : found->second);
        }
    }
    std::ofstream(copy / "SKY" / "c" / "0" / "0" / "0" / "0" / "0", std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char*>(chunk.data()), static_cast<std::streamsize>(chunk.size() * sizeof(float)));

    auto loader = FileLoader::GetLoader(copy.string());
    ASSERT_NE(loader, nullptr);
    loader->OpenFile("");
    const casacore::Slicer slicer(casacore::IPosition(4, 0, 0, 0, 0), casacore::IPosition(4, 2, kHeight, 1, 1));
    casacore::Array<float> data(slicer.length());
    ASSERT_TRUE(loader->GetSlice(data, StokesSlicer(StokesSource(), slicer)));
    // Read it again into an array that is not contiguous, a part of a larger array
    casacore::Array<float> larger(casacore::IPosition(4, 3, kHeight, 1, 1), 7.0f);
    casacore::Array<float> part = larger(casacore::Slicer(casacore::IPosition(4, 0, 0, 0, 0), slicer.length()));
    ASSERT_FALSE(part.contiguousStorage());
    ASSERT_TRUE(loader->GetSlice(part, StokesSlicer(StokesSource(), slicer)));
    CartaZarrImage image(copy.string(), "SKY");
    const casacore::Array<float> direct = image.getSlice(slicer);
    for (const auto& read : {data, part, direct}) {
        for (int x = 0; x < 2; ++x) {
            for (int y = 0; y < kHeight; ++y) {
                const float value = read(casacore::IPosition(4, x, y, 0, 0));
                if (const auto found = infinite.find({x, y}); found != infinite.end()) {
                    EXPECT_EQ(value, found->second) << "x=" << x << " y=" << y;
                } else if (!ExpectedFlag(x, y)) {
                    EXPECT_TRUE(std::isnan(value)) << "x=" << x << " y=" << y << " value=" << value;
                } else {
                    EXPECT_FLOAT_EQ(value, ExpectedValue(x, y, 0, 0)) << "x=" << x << " y=" << y;
                }
            }
        }
    }
    const casacore::Array<bool> mask = image.getMaskSlice(slicer);
    for (int x = 0; x < 2; ++x) {
        for (int y = 0; y < kHeight; ++y) {
            EXPECT_EQ(mask(casacore::IPosition(4, x, y, 0, 0)), !infinite.count({x, y}) && ExpectedFlag(x, y)) << "x=" << x << " y=" << y;
        }
    }
    // The rest of the larger array is left as it was
    for (int y = 0; y < kHeight; ++y) {
        EXPECT_FLOAT_EQ(larger(casacore::IPosition(4, 2, y, 0, 0)), 7.0f) << "y=" << y;
    }
}

// A loader's read fails for a slice with a chunk that cannot be decoded. Its other slices still read.
TEST_F(ZarrImageTest, ALoaderReadOfAChunkThatWillNotDecodeFails) {
    const auto copy = EditedFixture("loader_broken_chunk.zarr", [](const std::string& text) { return text; });
    const auto chunk = copy / "SKY" / "c" / "0" / "0" / "0" / "0" / "0";
    std::filesystem::resize_file(chunk, std::filesystem::file_size(chunk) / 2);

    auto loader = FileLoader::GetLoader(copy.string());
    ASSERT_NE(loader, nullptr);
    loader->OpenFile("");
    const casacore::Slicer broken(casacore::IPosition(4, 0, 0, 0, 0), casacore::IPosition(4, kWidth, kHeight, 1, 1));
    casacore::Array<float> data(broken.length());
    EXPECT_FALSE(loader->GetSlice(data, StokesSlicer(StokesSource(), broken)));

    const casacore::Slicer whole(casacore::IPosition(4, 0, 0, 1, 0), casacore::IPosition(4, kWidth, kHeight, 1, 1));
    ASSERT_TRUE(loader->GetSlice(data, StokesSlicer(StokesSource(), whole)));
    EXPECT_FLOAT_EQ(data(casacore::IPosition(4, 1, 0, 0, 0)), ExpectedValue(1, 0, 1, 0));
}

// Statistics over a chunk that cannot be decoded fail. casacore's read throws, but the statistics do not.
// They often run on a worker thread, where an exception would end the backend.
TEST_F(ZarrImageTest, StatisticsOverAChunkThatWillNotDecodeFail) {
    const auto copy = EditedFixture("stats_broken_chunk.zarr", [](const std::string& text) { return text; });
    const auto chunk = copy / "SKY" / "c" / "0" / "1" / "0" / "0" / "0";
    std::filesystem::resize_file(chunk, std::filesystem::file_size(chunk) / 2);

    CartaZarrImage image(copy.string());
    std::map<CARTA::StatsType, std::vector<double>> values;
    bool ok = true;
    EXPECT_NO_THROW(ok = CalcStatsValues(values, {CARTA::StatsType::NumPixels, CARTA::StatsType::Mean}, image, true));
    EXPECT_FALSE(ok);
    EXPECT_TRUE(values.empty());
}

// A channel with a chunk that cannot be decoded has no statistics and no tiles, rather than those of zeros.
// The failure is not cached, and the other channels still read.
TEST_F(ZarrImageTest, AChannelThatWillNotReadHasNoStatisticsOrTiles) {
    const auto copy = EditedFixture("frame_broken_chunk.zarr", [](const std::string& text) { return text; });
    const auto chunk = copy / "SKY" / "c" / "0" / "1" / "0" / "0" / "0";
    std::filesystem::resize_file(chunk, std::filesystem::file_size(chunk) / 2);

    auto loader = std::shared_ptr<FileLoader>(FileLoader::GetLoader(copy.string()));
    ASSERT_NE(loader, nullptr);
    auto frame = std::make_shared<Frame>(0, loader, "");
    ASSERT_TRUE(frame->IsValid()) << frame->GetErrorMessage();
    ASSERT_EQ(frame->CurrentZ(), 0);

    BasicStats<float> stats;
    EXPECT_FALSE(frame->GetBasicStats(1, 0, stats));
    EXPECT_FALSE(frame->GetBasicStats(1, 0, stats));
    CARTA::RasterTileData tile_data;
    bool error = false;
    EXPECT_FALSE(frame->FillRasterTileData(tile_data, Tile{0, 0, 0}, 1, 0, CARTA::CompressionType::NONE, 0, false, error));

    ASSERT_TRUE(frame->GetBasicStats(1, 1, stats)) << "the same channel in another Stokes reads";
    std::size_t unflagged = 0;
    for (int x = 0; x < kWidth; ++x) {
        for (int y = 0; y < kHeight; ++y) {
            unflagged += ExpectedFlag(x, y) ? 1 : 0;
        }
    }
    EXPECT_EQ(stats.num_pixels, unflagged);
}

// Two threads read their own planes of one image. Each thread gets its own pixels and masks.
TEST_F(ZarrImageTest, ThreadsReadingOneImageGetTheirOwnPlanes) {
    CartaZarrImage image(kZarrFixture.string());
    const auto read_plane = [&](int z, int& wrong) {
        const casacore::Slicer plane(casacore::IPosition(4, 0, 0, z, 0), casacore::IPosition(4, kWidth, kHeight, 1, 1));
        for (int round = 0; round < 50; ++round) {
            casacore::Array<float> pixels;
            image.getSlice(pixels, plane);
            casacore::Array<bool> mask;
            image.getMaskSlice(mask, plane);
            for (int y = 0; y < kHeight; ++y) {
                for (int x = 0; x < kWidth; ++x) {
                    const casacore::IPosition at(4, x, y, 0, 0);
                    const bool good = ExpectedFlag(x, y);
                    if (mask(at) != good || (good && pixels(at) != ExpectedValue(x, y, z, 0))) {
                        ++wrong;
                    }
                }
            }
        }
    };
    int wrong_0 = 0;
    int wrong_1 = 0;
    std::thread first(read_plane, 0, std::ref(wrong_0));
    std::thread second(read_plane, 1, std::ref(wrong_1));
    first.join();
    second.join();
    EXPECT_EQ(wrong_0, 0);
    EXPECT_EQ(wrong_1, 0);
}

// The whole mask is a lattice of its own. So casacore can concatenate Zarr images, for example the Stokes
// files of a hypercube. It can keep reading the mask after the images it was given are destroyed.
TEST_F(ZarrImageTest, TheMaskIsALatticeThatOutlivesTheImage) {
    casacore::LatticeConcat<float> concat(3);
    {
        CartaZarrImage first(kZarrFixture.string());
        CartaZarrImage second(kZarrFixture.string());
        EXPECT_FALSE(first.pixelMask().isWritable());
        EXPECT_EQ(first.pixelMask().shape(), first.shape());
        concat.setLattice(first);
        concat.setLattice(second);
    }
    ASSERT_TRUE(concat.hasPixelMask());

    const casacore::Slicer plane(casacore::IPosition(4, 0, 0, 0, kStokes), casacore::IPosition(4, kWidth, kHeight, 1, 1));
    casacore::Array<bool> mask;
    concat.getMaskSlice(mask, plane);
    // Read again through the concatenation's mask lattice. It reads the masks of the images it was given.
    casacore::Array<bool> from_lattice;
    concat.pixelMask().getSlice(from_lattice, plane);
    for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
            EXPECT_EQ(mask(casacore::IPosition(4, x, y, 0, 0)), ExpectedFlag(x, y)) << "x=" << x << " y=" << y;
            EXPECT_EQ(from_lattice(casacore::IPosition(4, x, y, 0, 0)), ExpectedFlag(x, y)) << "x=" << x << " y=" << y;
        }
    }
}

// The fixture has one plane per chunk, and a chunk is 2 by 5 pixels in (l, m). The cursor is made of
// whole chunks. It grows within the advised maximum, here up to the whole plane.
TEST_F(ZarrImageTest, NiceCursorShapeIsTheChunk) {
    auto image = ImageThroughLoader(kZarrFixture);
    ASSERT_NE(image, nullptr);

    const auto cursor = image->niceCursorShape(image->advisedMaxPixels());
    ASSERT_EQ(cursor.size(), 4);
    EXPECT_EQ(cursor(0), kWidth);
    EXPECT_EQ(cursor(1), kHeight);
    EXPECT_EQ(cursor(2), 1);
    EXPECT_EQ(cursor(3), 1);
    EXPECT_LE(cursor.product(), static_cast<casacore::Int>(image->advisedMaxPixels()));
}

// The image is 4 pixels wide, and here a chunk is 3 pixels wide. The cursor covers the whole width.
// It does not stop at one chunk, which would leave a second read of 1 pixel.
TEST_F(ZarrImageTest, NiceCursorShapeCoversAnAxisThatIsNotWholeChunks) {
    const auto copy = EditedFixture("chunk_not_dividing.zarr", [](const std::string& text) {
        return std::regex_replace(
            text, std::regex(R"("chunk_shape"\s*:\s*\[\s*1\s*,\s*1\s*,\s*1\s*,\s*2\s*,)"), R"("chunk_shape": [1, 1, 1, 3,)");
    });
    ZarrStores::Instance().Clear();
    auto image = ImageThroughLoader(copy);
    ASSERT_NE(image, nullptr);
    const auto cursor = image->niceCursorShape(image->advisedMaxPixels());
    ASSERT_EQ(cursor.size(), 4);
    EXPECT_EQ(cursor(0), kWidth);
    EXPECT_EQ(cursor(1), kHeight);
    // With room for only one chunk, the cursor stays one chunk wide
    const auto one_chunk = image->niceCursorShape(3 * kHeight);
    EXPECT_EQ(one_chunk(0), 3);
    EXPECT_EQ(one_chunk(1), kHeight);
}

// A chunk declared longer than an int is clipped to the image. It does not become a step of zero.
TEST_F(ZarrImageTest, NiceCursorShapeClipsAChunkLongerThanAnInt) {
    for (const char* extent : {"4294967296", "3000000000"}) {
        const auto copy = EditedFixture(std::string("wide_chunk_") + extent + ".zarr", [&](const std::string& text) {
            return std::regex_replace(text, std::regex(R"("chunk_shape"\s*:\s*\[\s*1\s*,\s*1\s*,\s*1\s*,\s*2\s*,)"),
                std::string(R"("chunk_shape": [1, 1, 1, )") + extent + ",");
        });
        ZarrStores::Instance().Clear();
        auto image = ImageThroughLoader(copy);
        ASSERT_NE(image, nullptr) << "a chunk " << extent << " long was not opened";
        const auto cursor = image->niceCursorShape(image->advisedMaxPixels());
        ASSERT_EQ(cursor.size(), 4);
        EXPECT_EQ(cursor(0), kWidth) << "a chunk " << extent << " long";
        EXPECT_EQ(cursor(1), kHeight) << "a chunk " << extent << " long";
        EXPECT_EQ(cursor(2), 1);
        EXPECT_EQ(cursor(3), 1);
    }
}
