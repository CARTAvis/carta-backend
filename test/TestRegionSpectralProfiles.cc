/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <limits>

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <H5Cpp.h>

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/images/Images/TempImage.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <future>
#include <random>
#include <thread>

#include "CommonTestUtilities.h"
#include "ExpectedStatistics.h"
#include "ImageData/FileLoader.h"
#include "ImageData/Fits/FitsLoader.h"
#include "ImageData/Hdf5/Hdf5Loader.h"
#include "ReadHookImage.h"
#include "Region/Region.h"
#include "Region/RegionHandler.h"
#include "src/Frame/Frame.h"

using namespace carta;

namespace {

// A copy of a 32-bit FITS image whose pixel (3, 7) is +inf in channel 0 and -inf in channel 1
fs::path CopyFitsWithInfinities(const fs::path& image_path) {
    auto copy_path = TestRoot() / "data" / "generated" / fmt::format("{}_infinities.fits", image_path.stem().string());
    fs::remove(copy_path);
    fs::copy_file(image_path, copy_path);

    fitsfile* fptr(nullptr);
    int status(0);
    fits_open_diskfile(&fptr, copy_path.c_str(), READWRITE, &status);
    for (long channel : {0L, 1L}) {
        float value = channel == 0 ? std::numeric_limits<float>::infinity() : -std::numeric_limits<float>::infinity();
        std::vector<long> pixel = {4, 8, channel + 1};
        fits_write_pix(fptr, TFLOAT, pixel.data(), 1, &value, &status);
    }
    EXPECT_EQ(status, 0);
    int close_status(0);
    if (fptr) {
        fits_close_file(fptr, &close_status);
    }
    return copy_path;
}

} // namespace

class RegionSpectralProfileTest : public ::testing::Test {
public:
    static CARTA::SetSpectralRequirements SetSpectralRequirements(int32_t file_id, int32_t region_id, std::string coordinate) {
        CARTA::SetSpectralRequirements set_spectral_requirements;
        set_spectral_requirements.set_file_id(file_id);
        set_spectral_requirements.set_region_id(region_id);
        auto* spectral_profiles = set_spectral_requirements.add_spectral_profiles();
        spectral_profiles->set_coordinate(coordinate);
        spectral_profiles->add_stats_types(CARTA::StatsType::NumPixels);
        spectral_profiles->add_stats_types(CARTA::StatsType::Sum);
        spectral_profiles->add_stats_types(CARTA::StatsType::FluxDensity);
        spectral_profiles->add_stats_types(CARTA::StatsType::Mean);
        spectral_profiles->add_stats_types(CARTA::StatsType::RMS);
        spectral_profiles->add_stats_types(CARTA::StatsType::Sigma);
        spectral_profiles->add_stats_types(CARTA::StatsType::SumSq);
        spectral_profiles->add_stats_types(CARTA::StatsType::Min);
        spectral_profiles->add_stats_types(CARTA::StatsType::Max);
        spectral_profiles->add_stats_types(CARTA::StatsType::Extrema);
        return set_spectral_requirements;
    }

    static bool SetRegion(carta::RegionHandler& region_handler, int file_id, int& region_id, const std::vector<float>& points,
        std::shared_ptr<casacore::CoordinateSystem> csys, bool is_annotation) {
        std::vector<CARTA::Point> control_points;
        for (auto i = 0; i < points.size(); i += 2) {
            control_points.push_back(Message::Point(points[i], points[i + 1]));
        }

        // Define RegionState and set region
        CARTA::RegionType region_type;
        if (control_points.size() > 1) {
            region_type = is_annotation ? CARTA::ANNPOLYGON : CARTA::POLYGON;
        } else {
            region_type = is_annotation ? CARTA::ANNPOINT : CARTA::POINT;
        }
        RegionState region_state(file_id, region_type, control_points, 0.0);
        return region_handler.SetRegion(region_id, region_state, csys);
    }

    static bool SpectralProfile(const fs::path& image_path, const std::vector<float>& points, CARTA::SpectralProfileData& spectral_data,
        bool is_annotation = false) {
        auto loader = carta::FileLoader::GetLoader(image_path);
        std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
        carta::RegionHandler region_handler;

        // Set polygon or point region
        int file_id(0), region_id(-1);
        auto csys = frame->CoordinateSystem();
        if (!SetRegion(region_handler, file_id, region_id, points, csys, is_annotation)) {
            return false;
        }

        // Set spectral requirements (Message requests 10 stats types)
        auto spectral_req_message = SetSpectralRequirements(file_id, region_id, "z");
        std::vector<CARTA::SetSpectralRequirements_SpectralConfig> spectral_requirements = {
            spectral_req_message.spectral_profiles().begin(), spectral_req_message.spectral_profiles().end()};
        if (!region_handler.SetSpectralRequirements(region_id, file_id, frame, spectral_requirements)) {
            return false;
        }

        // Get spectral profile
        return region_handler.FillSpectralProfileData(
            [&](CARTA::SpectralProfileData profile_data) { spectral_data = profile_data; }, region_id, file_id, false);
    }

    static std::vector<double> GetExpectedMeanProfile(fs::path& image_path, int num_channels, CARTA::RegionType type) {
        // Read image for profile for box region blc (0,0) trc (3,3) or point (3,3)
        FitsDataReader reader(image_path);
        std::vector<double> profile;
        if (type == CARTA::POLYGON) {
            for (hsize_t i = 0; i < num_channels; ++i) {
                auto channel_data = reader.ReadRegion({0, 0, i}, {4, 4, i + 1});
                double sum = std::accumulate(channel_data.begin(), channel_data.end(), 0.0);
                double mean = sum / channel_data.size();
                profile.push_back(mean);
            }
        } else {
            hsize_t chan = num_channels;
            auto channel_data = reader.ReadRegion({3, 3, 0}, {4, 4, chan});
            for (float data : channel_data) {
                profile.push_back(data);
            }
        }
        return profile;
    }
};

TEST_F(RegionSpectralProfileTest, TestPolygonSpectralProfile) {
    // Box described as 4-corner polygon
    auto image_path = FitsImages() / "noise_3d.fits";
    int num_channels = 10;
    std::vector<float> points = {0.0, 0.0, 0.0, 3.0, 3.0, 3.0, 3.0, 0.0};
    CARTA::SpectralProfileData spectral_data;
    bool ok = SpectralProfile(image_path, points, spectral_data);

    // Check spectral profiles
    ASSERT_TRUE(ok);
    ASSERT_EQ(spectral_data.file_id(), 0);
    ASSERT_EQ(spectral_data.region_id(), 1);
    ASSERT_EQ(spectral_data.stokes(), 0);
    ASSERT_EQ(spectral_data.progress(), 1.0);

    auto num_profiles = spectral_data.profiles_size();
    // Expected types set in Message::SetSpectralRequirements
    std::vector<CARTA::StatsType> expected_types = {CARTA::StatsType::NumPixels, CARTA::StatsType::Sum, CARTA::StatsType::FluxDensity,
        CARTA::StatsType::Mean, CARTA::StatsType::RMS, CARTA::StatsType::Sigma, CARTA::StatsType::SumSq, CARTA::StatsType::Min,
        CARTA::StatsType::Max, CARTA::StatsType::Extrema};
    ASSERT_EQ(num_profiles, expected_types.size());

    for (int i = 0; i < num_profiles; ++i) {
        auto profile = spectral_data.profiles(i);
        ASSERT_EQ(profile.coordinate(), "z");
        ASSERT_EQ(profile.stats_type(), expected_types[i]);
        auto values = profile.raw_values_fp64();    // string (bytes)
        ASSERT_EQ(values.size(), num_channels * 8); // double (8-byte) values

        if (profile.stats_type() == CARTA::StatsType::Mean) {
            auto expected_profile = GetExpectedMeanProfile(image_path, num_channels, CARTA::POLYGON);
            auto actual_profile = GetSpectralProfileValues<double>(profile);
            CmpVectors<double>(actual_profile, expected_profile);
        }
    }
}

TEST_F(RegionSpectralProfileTest, TestMixedProfilesKeepBasicStatisticsOnLoader) {
    class TrackingLoader : public Hdf5Loader {
    public:
        using Hdf5Loader::Hdf5Loader;
        bool used = false;
        bool GetRegionSpectralData(int id, const AxisRange& range, int stokes, const casacore::ArrayLattice<bool>& mask,
            const casacore::IPosition& origin, std::mutex& mutex, std::map<CARTA::StatsType, std::vector<double>>& results, float& progress,
            const SpectralReadWanted& still_wanted) override {
            used = true;
            return Hdf5Loader::GetRegionSpectralData(id, range, stokes, mask, origin, mutex, results, progress, still_wanted);
        }
    };
    auto loader = std::make_shared<TrackingLoader>(Hdf5Images() / "10x10x10.hdf5");
    auto frame = std::make_shared<Frame>(0, loader, "0");
    carta::RegionHandler handler;
    int region_id(-1);
    ASSERT_TRUE(SetRegion(handler, 0, region_id, {0, 0, 0, 3, 3, 3, 3, 0}, frame->CoordinateSystem(), false));
    CARTA::SetSpectralRequirements_SpectralConfig config;
    config.set_coordinate("z");
    CARTA::SpectralProfileData data;
    auto receive = [&](CARTA::SpectralProfileData response) {
        EXPECT_LT(data.progress(), 1.0f);
        EXPECT_GE(response.progress(), data.progress());
        data = response;
    };
    config.add_stats_types(CARTA::StatsType::MedAbsDevMed);
    ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {config}));
    ASSERT_TRUE(handler.FillSpectralProfileData(receive, region_id, 0, false));
    EXPECT_FALSE(loader->used);
    EXPECT_EQ(data.progress(), 1.0f);

    data.Clear();
    config.add_stats_types(CARTA::StatsType::Median);
    config.add_stats_types(CARTA::StatsType::Mean);
    ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {config}));
    ASSERT_TRUE(handler.FillSpectralProfileData(receive, region_id, 0, false));
    EXPECT_EQ(data.progress(), 1.0f);
    EXPECT_TRUE(loader->used);
    ASSERT_EQ(data.profiles_size(), 2);
    auto pixels = Hdf5DataReader(Hdf5Images() / "10x10x10.hdf5").ReadRegion({0, 0, 0, 0}, {4, 4, 1, 1});
    EXPECT_DOUBLE_EQ(GetSpectralProfileValues<double>(data.profiles(0)).at(0), ExpectedStatistics(pixels).at(CARTA::StatsType::Median));
    EXPECT_NEAR(GetSpectralProfileValues<double>(data.profiles(1)).at(0), std::accumulate(pixels.begin(), pixels.end(), 0.0) / 16, 1e-6);

    data.Clear();
    loader->used = false;
    config.add_stats_types(CARTA::StatsType::FluxDensity);
    ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {config}));
    ASSERT_TRUE(handler.FillSpectralProfileData(receive, region_id, 0, false));
    EXPECT_TRUE(loader->used);
}

TEST_F(RegionSpectralProfileTest, TestExtraStatisticsAfterBasicProfile) {
    for (const auto& image_path : {FitsImages() / "noise_3d.fits", Hdf5Images() / "10x10x10.hdf5"}) {
        SCOPED_TRACE(image_path.string());
        std::shared_ptr<DataReader> reader;
        if (image_path.extension() == ".fits") {
            reader = std::make_shared<FitsDataReader>(image_path);
        } else {
            reader = std::make_shared<Hdf5DataReader>(image_path);
        }
        auto loader = FileLoader::GetLoader(image_path);
        auto frame = std::make_shared<Frame>(0, loader, "0");
        carta::RegionHandler handler;
        int region_id(-1);
        ASSERT_TRUE(SetRegion(handler, 0, region_id, {0, 0, 0, 3, 3, 3, 3, 0}, frame->CoordinateSystem(), false));
        CARTA::SetSpectralRequirements_SpectralConfig config;
        config.set_coordinate("z");
        config.add_stats_types(CARTA::StatsType::Mean);
        CARTA::SpectralProfileData data;
        auto receive = [&data](CARTA::SpectralProfileData response) { data = response; };
        ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {config}));
        ASSERT_TRUE(handler.FillSpectralProfileData(receive, region_id, 0, false));
        for (auto type : {CARTA::StatsType::Median, CARTA::StatsType::Q1, CARTA::StatsType::Q3, CARTA::StatsType::Quartile,
                 CARTA::StatsType::MedAbsDevMed}) {
            config.add_stats_types(type);
            ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {config}));
            ASSERT_TRUE(handler.FillSpectralProfileData(receive, region_id, 0, false));
            EXPECT_EQ(data.progress(), 1.0);
            bool found(false);
            for (const auto& profile : data.profiles()) {
                if (profile.stats_type() == type) {
                    found = true;
                    auto values = GetSpectralProfileValues<double>(profile);
                    ASSERT_EQ(values.size(), frame->Depth());
                    for (hsize_t z = 0; z < values.size(); ++z) {
                        auto pixels = reader->ReadRegion({0, 0, z, 0}, {4, 4, z + 1, 1});
                        EXPECT_NEAR(values[z], ExpectedStatistics(pixels).at(type), 1e-7) << "channel " << z;
                    }
                }
            }
            EXPECT_TRUE(found);
        }
    }
}

TEST_F(RegionSpectralProfileTest, TestComputedStokesExtraStatisticsUseDerivedPixels) {
    auto image = std::make_shared<casacore::TempImage<float>>(
        casacore::TiledShape(casacore::IPosition(4, 2, 2, 4, 12)), casacore::CoordinateUtil::defaultCoords4D());
    auto loader = FileLoader::GetLoader(image, "computed-stats-test");
    auto frame = std::make_shared<Frame>(0, loader, "0");
    auto axes = frame->Axes();
    int intensity_stokes, q_stokes, u_stokes;
    ASSERT_TRUE(frame->GetStokesTypeIndex("I", intensity_stokes));
    ASSERT_TRUE(frame->GetStokesTypeIndex("Q", q_stokes));
    ASSERT_TRUE(frame->GetStokesTypeIndex("U", u_stokes));

    casacore::Array<float> pixels(image->shape(), 0.0F);
    for (int z = 0; z < frame->Depth(); ++z) {
        for (int y = 0; y < 2; ++y) {
            for (int x = 0; x < 2; ++x) {
                casacore::IPosition position(4, 0);
                position(axes.x) = x;
                position(axes.y) = y;
                position(axes.z) = z;
                position(axes.stokes) = intensity_stokes;
                pixels(position) = (y == 0 ? (x == 0 ? 10.0F : 20.0F) : (x == 0 ? 30.0F : 40.0F));
                position(axes.stokes) = q_stokes;
                pixels(position) = (y == 0 ? (x == 0 ? 1.0F : 4.0F) : (x == 0 ? 9.0F : 16.0F)) * (z + 1);
                position(axes.stokes) = u_stokes;
                pixels(position) = 0.0F;
            }
        }
    }
    image->put(pixels);

    carta::RegionHandler handler;
    int region_id(-1);
    // The square covers all 4 pixels: PFlinear = 100 Q / I is 10, 20, 30 and 40 times (z + 1).
    ASSERT_TRUE(SetRegion(handler, 0, region_id, {0, 0, 0, 1, 1, 1, 1, 0}, frame->CoordinateSystem(), false));
    CARTA::SetSpectralRequirements_SpectralConfig config;
    config.set_coordinate("PFlinearz");
    for (auto type : {CARTA::StatsType::Median, CARTA::StatsType::MedAbsDevMed, CARTA::StatsType::Q1, CARTA::StatsType::Q3,
             CARTA::StatsType::Quartile}) {
        config.add_stats_types(type);
    }
    ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {config}));

    CARTA::SpectralProfileData data;
    ASSERT_TRUE(handler.FillSpectralProfileData([&data](CARTA::SpectralProfileData response) { data = response; }, region_id, 0, false));
    ASSERT_EQ(data.progress(), 1.0);
    ASSERT_EQ(data.profiles_size(), 5);
    for (const auto& profile : data.profiles()) {
        auto values = GetSpectralProfileValues<double>(profile);
        ASSERT_EQ(values.size(), 12);
        for (int z = 0; z < 12; ++z) {
            const double scale = z + 1;
            // casacore takes the mean of the two middle values for the median, and the lower one for each quartile.
            if (profile.stats_type() == CARTA::StatsType::Median) {
                EXPECT_DOUBLE_EQ(values[z], 25.0 * scale);
            } else if (profile.stats_type() == CARTA::StatsType::MedAbsDevMed) {
                EXPECT_DOUBLE_EQ(values[z], 10.0 * scale);
            } else if (profile.stats_type() == CARTA::StatsType::Q1) {
                EXPECT_DOUBLE_EQ(values[z], 10.0 * scale);
            } else if (profile.stats_type() == CARTA::StatsType::Q3) {
                EXPECT_DOUBLE_EQ(values[z], 30.0 * scale);
            } else if (profile.stats_type() == CARTA::StatsType::Quartile) {
                EXPECT_DOUBLE_EQ(values[z], 20.0 * scale);
            }
        }
    }
}

TEST_F(RegionSpectralProfileTest, TestDroppedExtraStatisticStopsWhileOtherProfilesComplete) {
    // Deselect Median from [Mean, Median] during the calculation: the Median pass stops, and Mean still completes.
    const int depth = 4 * INIT_DELTA_Z;
    carta::RegionHandler handler;
    int region_id(-1);
    std::shared_ptr<Frame> frame;
    CARTA::SetSpectralRequirements_SpectralConfig config;
    config.set_coordinate("z");
    config.add_stats_types(CARTA::StatsType::Mean);
    bool dropped(false);
    auto image = std::make_shared<ReadHookImage>(casacore::IPosition(3, 4, 4, depth), [&](const casacore::Slicer& section) {
        if (!dropped && frame && section.start()(2) >= INIT_DELTA_Z) {
            dropped = true;
            ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {config}));
        }
    });
    casacore::Array<float> pixels(image->shape());
    indgen(pixels);
    image->put(pixels);
    frame = std::make_shared<Frame>(0, FileLoader::GetLoader(image, "read-hook-test"), "0");
    ASSERT_TRUE(SetRegion(handler, 0, region_id, {0, 0, 0, 3, 3, 3, 3, 0}, frame->CoordinateSystem(), false));
    auto mean_and_median = config;
    mean_and_median.add_stats_types(CARTA::StatsType::Median);
    ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {mean_and_median}));

    CARTA::SpectralProfileData data;
    ASSERT_TRUE(handler.FillSpectralProfileData([&data](CARTA::SpectralProfileData response) { data = response; }, region_id, 0, false));
    ASSERT_TRUE(dropped);
    ASSERT_EQ(data.progress(), 1.0);
    ASSERT_EQ(data.profiles_size(), 2);
    for (const auto& profile : data.profiles()) {
        auto values = GetSpectralProfileValues<double>(profile);
        if (profile.stats_type() == CARTA::StatsType::Mean) {
            ASSERT_EQ(values.size(), depth);
            for (int z = 0; z < depth; ++z) {
                EXPECT_DOUBLE_EQ(values[z], 16.0 * z + 7.5) << "channel " << z;
            }
        } else {
            // The deselected profile is sent as one NaN, like any statistic without a result.
            ASSERT_EQ(values.size(), 1) << "Median was calculated after it was deselected";
            EXPECT_TRUE(std::isnan(values[0]));
        }
    }

    // The incomplete Median profile is not cached: requiring it again calculates it in full.
    ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {mean_and_median}));
    ASSERT_TRUE(handler.FillSpectralProfileData([&data](CARTA::SpectralProfileData response) { data = response; }, region_id, 0, false));
    ASSERT_EQ(data.profiles_size(), 1);
    ASSERT_EQ(data.profiles(0).stats_type(), CARTA::StatsType::Median);
    auto medians = GetSpectralProfileValues<double>(data.profiles(0));
    ASSERT_EQ(medians.size(), depth);
    for (int z = 0; z < depth; ++z) {
        EXPECT_DOUBLE_EQ(medians[z], 16.0 * z + 7.5) << "channel " << z;
    }
}

TEST_F(RegionSpectralProfileTest, TestDroppedQuantileNotCachedWhileAnotherQuantileContinues) {
    // Quantiles are calculated together: after Median is deselected from [Q1, Median], the pass for Q1 still returns Median.
    // The incomplete Median profile must not be cached.
    const int depth = 4 * INIT_DELTA_Z;
    carta::RegionHandler handler;
    int region_id(-1);
    std::shared_ptr<Frame> frame;
    CARTA::SetSpectralRequirements_SpectralConfig q1_only;
    q1_only.set_coordinate("z");
    q1_only.add_stats_types(CARTA::StatsType::Q1);
    bool dropped(false);
    auto image = std::make_shared<ReadHookImage>(casacore::IPosition(3, 4, 4, depth));
    casacore::Array<float> pixels(image->shape());
    indgen(pixels);
    image->put(pixels);
    frame = std::make_shared<Frame>(0, FileLoader::GetLoader(image, "read-hook-test"), "0");
    image->SetReadHook([&](const casacore::Slicer& section) {
        // Slow reads keep the chunks small, so that several follow the change.
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        if (!dropped && section.start()(2) >= INIT_DELTA_Z) {
            dropped = true;
            ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {q1_only}));
        }
    });
    ASSERT_TRUE(SetRegion(handler, 0, region_id, {0, 0, 0, 3, 3, 3, 3, 0}, frame->CoordinateSystem(), false));
    auto q1_and_median = q1_only;
    q1_and_median.add_stats_types(CARTA::StatsType::Median);
    ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {q1_and_median}));

    CARTA::SpectralProfileData data;
    auto receive = [&data](CARTA::SpectralProfileData response) { data = response; };
    ASSERT_TRUE(handler.FillSpectralProfileData(receive, region_id, 0, false));
    ASSERT_TRUE(dropped);
    ASSERT_EQ(data.progress(), 1.0);
    image->SetReadHook(nullptr);

    // Requiring Median again calculates it in full instead of returning the incomplete profile.
    ASSERT_TRUE(handler.SetSpectralRequirements(region_id, 0, frame, {q1_and_median}));
    ASSERT_TRUE(handler.FillSpectralProfileData(receive, region_id, 0, false));
    ASSERT_EQ(data.profiles_size(), 1);
    ASSERT_EQ(data.profiles(0).stats_type(), CARTA::StatsType::Median);
    auto medians = GetSpectralProfileValues<double>(data.profiles(0));
    ASSERT_EQ(medians.size(), depth);
    for (int z = 0; z < depth; ++z) {
        EXPECT_DOUBLE_EQ(medians[z], 16.0 * z + 7.5) << "channel " << z;
    }
}

TEST_F(RegionSpectralProfileTest, TestAnnPolygonSpectralProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> points = {0.0, 0.0, 0.0, 3.0, 3.0, 3.0, 3.0, 0.0};
    CARTA::SpectralProfileData spectral_data;
    bool ok = SpectralProfile(image_path, points, spectral_data, true);
    ASSERT_FALSE(ok);
}

TEST_F(RegionSpectralProfileTest, TestPointSpectralProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    int num_channels = 10;
    std::vector<float> points = {3.0, 3.0};
    CARTA::SpectralProfileData spectral_data;
    bool ok = SpectralProfile(image_path, points, spectral_data);

    // Check spectral profiles
    ASSERT_TRUE(ok);
    ASSERT_EQ(spectral_data.file_id(), 0);
    ASSERT_EQ(spectral_data.region_id(), 1);
    ASSERT_EQ(spectral_data.stokes(), 0);
    ASSERT_EQ(spectral_data.progress(), 1.0);

    auto num_profiles = spectral_data.profiles_size();
    // Expected types set in Message::SetSpectralRequirements
    std::vector<CARTA::StatsType> expected_types = {CARTA::StatsType::NumPixels, CARTA::StatsType::Sum, CARTA::StatsType::FluxDensity,
        CARTA::StatsType::Mean, CARTA::StatsType::RMS, CARTA::StatsType::Sigma, CARTA::StatsType::SumSq, CARTA::StatsType::Min,
        CARTA::StatsType::Max, CARTA::StatsType::Extrema};
    ASSERT_EQ(num_profiles, expected_types.size());

    for (int i = 0; i < num_profiles; ++i) {
        auto profile = spectral_data.profiles(i);
        ASSERT_EQ(profile.coordinate(), "z");
        ASSERT_EQ(profile.stats_type(), expected_types[i]);
        auto values = profile.raw_values_fp64();    // string (bytes)
        ASSERT_EQ(values.size(), num_channels * 8); // double (8-byte) values

        if (profile.stats_type() == CARTA::StatsType::Mean) {
            auto expected_profile = GetExpectedMeanProfile(image_path, num_channels, CARTA::POINT);
            auto actual_profile = GetSpectralProfileValues<double>(profile);
            CmpVectors<double>(actual_profile, expected_profile);
        }
    }
}

TEST_F(RegionSpectralProfileTest, TestAnnPointSpectralProfile) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> points = {3.0, 3.0};
    CARTA::SpectralProfileData spectral_data;
    bool ok = SpectralProfile(image_path, points, spectral_data, true);
    ASSERT_FALSE(ok);
}

TEST_F(RegionSpectralProfileTest, PointPixelValueStatsMatchImageStatistics) {
    // The stats that follow from the pixel value come from the loader for a FITS image. They must equal the image
    // statistics, which a request with Sigma still uses. An infinite pixel counts as a pixel in both.
    // NanCount is not compared, because the image statistics give NaN for it. casacore sums RMS and SumSq in floats.
    std::vector<CARTA::StatsType> pixel_value_stats = {CARTA::StatsType::NumPixels, CARTA::StatsType::Sum, CARTA::StatsType::Mean,
        CARTA::StatsType::RMS, CARTA::StatsType::SumSq, CARTA::StatsType::Min, CARTA::StatsType::Max, CARTA::StatsType::Extrema};

    std::vector<fs::path> images = {CopyFitsWithInfinities(FitsImages() / "noise_3d.fits")};
    for (std::string image : {"noise_3d.fits", "10x10x2_nans.fits", "10x10x5x2.fits", "10x10x2x5.fits", "10x10x2x2_nans.fits"}) {
        images.push_back(FitsImages() / image);
    }
    for (const auto& image_path : images) {
        const auto image = image_path.filename().string();
        auto loader = carta::FileLoader::GetLoader(image_path);
        std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

        // A new handler for each request, because a handler sends only the stats that it has not sent yet
        auto get_profiles = [&](const std::vector<CARTA::StatsType>& stats) {
            carta::RegionHandler region_handler;
            int file_id(0), region_id(-1);
            EXPECT_TRUE(SetRegion(region_handler, file_id, region_id, {3.0, 7.0}, frame->CoordinateSystem(), false));

            CARTA::SetSpectralRequirements_SpectralConfig config;
            config.set_coordinate("z");
            for (auto stat : stats) {
                config.add_stats_types(stat);
            }
            EXPECT_TRUE(region_handler.SetSpectralRequirements(region_id, file_id, frame, {config}));

            std::map<CARTA::StatsType, std::vector<double>> profiles;
            EXPECT_TRUE(region_handler.FillSpectralProfileData(
                [&](CARTA::SpectralProfileData data) {
                    if (data.progress() >= 1.0) {
                        for (auto& profile : data.profiles()) {
                            profiles[profile.stats_type()] = GetSpectralProfileValues<double>(profile);
                        }
                    }
                },
                region_id, file_id, false));
            return profiles;
        };

        auto actual = get_profiles(pixel_value_stats);
        auto all_stats = pixel_value_stats;
        all_stats.push_back(CARTA::StatsType::Sigma);
        auto expected = get_profiles(all_stats);

        for (auto stat : pixel_value_stats) {
            ASSERT_EQ(actual[stat].size(), frame->Depth()) << image;
            ASSERT_EQ(expected[stat].size(), frame->Depth()) << image;
            for (size_t i = 0; i < actual[stat].size(); ++i) {
                const auto where = fmt::format("{} stat {} channel {}", image, stat, i);
                if (std::isnan(expected[stat][i])) {
                    EXPECT_TRUE(std::isnan(actual[stat][i])) << where;
                } else if (std::isfinite(expected[stat][i]) && (stat == CARTA::StatsType::RMS || stat == CARTA::StatsType::SumSq)) {
                    ExpectRelativelyNear(actual[stat][i], expected[stat][i], 1e-6, where);
                } else {
                    EXPECT_EQ(actual[stat][i], expected[stat][i]) << where;
                }
            }
        }
    }
}

TEST_F(RegionSpectralProfileTest, FitsLoaderRegionStatsMatchImageStatistics) {
    // A FITS image reads the profile of a region through its loader, which calculates the stats. A gzip copy goes through
    // casacore image statistics. A copy with 64-bit pixels gives the same profile as the image, as the loader reads the
    // pixels as 32-bit floats, as casacore does. The last image has a beam per channel.
    // A polygon that is not a box, so that the mask leaves out pixels of the bounding box
    std::vector<std::pair<fs::path, std::vector<float>>> cases;
    for (std::string image :
        {"noise_3d.fits", "10x10x2_nans.fits", "10x10x5x2.fits", "10x10x2x5.fits", "10x10x2x2_nans.fits", "small_perplanebeam.fits"}) {
        cases.push_back({FitsImages() / image, {1, 1, 8, 2, 6, 8, 2, 6}});
    }
    // A wide image and a tall region, which the loader reads in more than one part for each channel
    cases.push_back({CopyFitsWithShape(FitsImages() / "noise_3d.fits", 2048, 600, 2), {100, 3, 900, 20, 700, 595, 150, 560}});

    for (const auto& [loader_path, points] : cases) {
        auto image = loader_path.filename().string();
        auto casacore_path = CopyFitsAsGzip(loader_path);
        auto double_path = CopyFitsAsDouble(loader_path);

        auto loader_frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(loader_path), "0");
        ASSERT_TRUE(loader_frame->UseLoaderSpectralData(casacore::IPosition(2, 8, 8))) << image;
        auto double_frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(double_path), "0");
        ASSERT_TRUE(double_frame->UseLoaderSpectralData(casacore::IPosition(2, 8, 8))) << image;
        auto casacore_frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(casacore_path), "0");
        ASSERT_FALSE(casacore_frame->UseLoaderSpectralData(casacore::IPosition(2, 8, 8))) << image;

        CARTA::SpectralProfileData actual, expected, from_double;
        ASSERT_TRUE(SpectralProfile(loader_path, points, actual)) << image;
        ASSERT_TRUE(SpectralProfile(casacore_path, points, expected)) << image;
        ASSERT_TRUE(SpectralProfile(double_path, points, from_double)) << image;
        ASSERT_EQ(actual.progress(), 1.0);
        ASSERT_EQ(actual.profiles_size(), 10);
        ASSERT_EQ(expected.profiles_size(), 10);
        ASSERT_EQ(from_double.profiles_size(), 10);

        for (int i = 0; i < actual.profiles_size(); ++i) {
            auto stat = actual.profiles(i).stats_type();
            ASSERT_EQ(stat, expected.profiles(i).stats_type());
            auto actual_values = GetSpectralProfileValues<double>(actual.profiles(i));
            auto expected_values = GetSpectralProfileValues<double>(expected.profiles(i));
            auto double_values = GetSpectralProfileValues<double>(from_double.profiles(i));
            ASSERT_EQ(actual_values.size(), expected_values.size()) << image << " stat " << stat;
            ASSERT_EQ(double_values.size(), actual_values.size()) << image << " stat " << stat;
            ASSERT_FALSE(actual_values.empty());
            for (size_t z = 0; z < actual_values.size(); ++z) {
                auto where = fmt::format("{} stat {} channel {}", image, (int)stat, z);
                if (std::isnan(actual_values[z])) {
                    EXPECT_TRUE(std::isnan(double_values[z])) << where << ", 64-bit pixels";
                } else {
                    EXPECT_EQ(double_values[z], actual_values[z]) << where << ", 64-bit pixels";
                }
                if (std::isnan(expected_values[z]) && (stat == CARTA::StatsType::NumPixels)) {
                    // Image statistics give no number of pixels when the channels that they read together have no
                    // valid pixel. The loader gives zero, as the HDF5 and Zarr loaders do.
                    EXPECT_EQ(actual_values[z], 0.0) << where;
                } else if (std::isnan(expected_values[z])) {
                    EXPECT_TRUE(std::isnan(actual_values[z])) << where << ", value " << actual_values[z];
                } else {
                    // The stats from squares differ more, because casacore squares the pixels as 32-bit floats
                    bool from_squares =
                        (stat == CARTA::StatsType::SumSq) || (stat == CARTA::StatsType::RMS) || (stat == CARTA::StatsType::Sigma);
                    double tolerance = (from_squares ? 1e-6 : 1e-9) * std::max(1.0, std::fabs(expected_values[z]));
                    EXPECT_NEAR(actual_values[z], expected_values[z], tolerance) << where;
                }
            }
        }
    }
}

class ComputedStokesSpectralProfileTest : public RegionSpectralProfileTest, public ::testing::WithParamInterface<std::string> {
public:
    void SetUp() override {
        // DataReader has no virtual destructor, so each reader is kept with its own type
        if (GetParam() == "fits") {
            _image_path = FitsImages() / "noise_iquv.fits";
            _fits_reader = std::make_unique<FitsDataReader>(_image_path);
            _reader = _fits_reader.get();
        } else {
            _image_path = Hdf5Images() / "noise_iquv.hdf5";
            _hdf5_reader = std::make_unique<Hdf5DataReader>(_image_path);
            _reader = _hdf5_reader.get();
        }
        _frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(_image_path), "0");
        _csys = _frame->CoordinateSystem();
        // Both images read the profiles of 4 x 4 boxes through the loader
        ASSERT_TRUE(_frame->UseLoaderSpectralData(casacore::IPosition(2, 4, 4)));
    }

    // Sets a box region with corners (x0, y0) and (x1, y1), or moves it there
    bool SetBox(float x0, float y0, float x1, float y1) {
        return SetRegion(_region_handler, _file_id, _region_id, {x0, y0, x0, y1, x1, y1, x1, y0}, _csys, false);
    }

    bool SetCoordinate(const std::string& coordinate) {
        auto message = SetSpectralRequirements(_file_id, _region_id, coordinate);
        std::vector<CARTA::SetSpectralRequirements_SpectralConfig> requirements = {
            message.spectral_profiles().begin(), message.spectral_profiles().end()};
        return _region_handler.SetSpectralRequirements(_region_id, _file_id, _frame, requirements);
    }

    bool GetProfile(CARTA::SpectralProfileData& spectral_data) {
        spectral_data.Clear();
        return _region_handler.FillSpectralProfileData(
            [&](CARTA::SpectralProfileData profile_data) { spectral_data = profile_data; }, _region_id, _file_id, false);
    }

    // Returns the mean of each channel of stokes `stokes` in the box from (x0, y0) to (x1, y1)
    std::vector<double> MeanProfile(hsize_t stokes, hsize_t x0, hsize_t y0, hsize_t x1, hsize_t y1) {
        std::vector<double> profile;
        for (hsize_t z = 0; z < DEPTH; ++z) {
            auto data = _reader->ReadRegion({x0, y0, z, stokes}, {x1 + 1, y1 + 1, z + 1, stokes + 1});
            profile.push_back(std::accumulate(data.begin(), data.end(), 0.0) / data.size());
        }
        return profile;
    }

    // Returns the Plinear mean profile of the box. RegionHandler combines the profiles of Q and U.
    std::vector<double> PlinearMeanProfile(hsize_t x0, hsize_t y0, hsize_t x1, hsize_t y1) {
        auto q = MeanProfile(1, x0, y0, x1, y1);
        auto u = MeanProfile(2, x0, y0, x1, y1);
        std::vector<double> profile;
        for (size_t z = 0; z < q.size(); ++z) {
            profile.push_back(std::sqrt(q[z] * q[z] + u[z] * u[z]));
        }
        return profile;
    }

    static std::vector<double> MeanValues(const CARTA::SpectralProfileData& spectral_data) {
        for (const auto& profile : spectral_data.profiles()) {
            if (profile.stats_type() == CARTA::StatsType::Mean) {
                return GetSpectralProfileValues<double>(profile);
            }
        }
        return {};
    }

    // The image noise_iquv has 5 channels
    static constexpr hsize_t DEPTH = 5;
    fs::path _image_path;
    std::unique_ptr<FitsDataReader> _fits_reader;
    std::unique_ptr<Hdf5DataReader> _hdf5_reader;
    DataReader* _reader = nullptr;
    std::shared_ptr<Frame> _frame;
    std::shared_ptr<casacore::CoordinateSystem> _csys;
    carta::RegionHandler _region_handler;
    int _file_id = 0;
    int _region_id = -1;
};

TEST_P(ComputedStokesSpectralProfileTest, PlinearProfileFollowsRegion) {
    CARTA::SpectralProfileData spectral_data;
    ASSERT_TRUE(SetBox(0, 0, 3, 3));
    ASSERT_TRUE(SetCoordinate("Plinearz"));
    ASSERT_TRUE(GetProfile(spectral_data));
    EXPECT_EQ(spectral_data.stokes(), CARTA::PolarizationType::Plinear);
    EXPECT_EQ(spectral_data.progress(), 1.0);
    CmpVectors<double>(MeanValues(spectral_data), PlinearMeanProfile(0, 0, 3, 3), 1e-6);

    ASSERT_TRUE(SetBox(4, 4, 7, 7));
    ASSERT_TRUE(GetProfile(spectral_data));
    EXPECT_EQ(spectral_data.progress(), 1.0);
    CmpVectors<double>(MeanValues(spectral_data), PlinearMeanProfile(4, 4, 7, 7), 1e-6);
}

// A profile of Q first caches the LCRegion of the image. Moving the region clears that cache.
TEST_P(ComputedStokesSpectralProfileTest, PlinearProfileAfterQProfileFollowsRegion) {
    CARTA::SpectralProfileData spectral_data;
    ASSERT_TRUE(SetBox(0, 0, 3, 3));
    ASSERT_TRUE(SetCoordinate("Qz"));
    ASSERT_TRUE(GetProfile(spectral_data));
    ASSERT_TRUE(SetCoordinate("Plinearz"));
    ASSERT_TRUE(GetProfile(spectral_data));
    EXPECT_EQ(spectral_data.stokes(), CARTA::PolarizationType::Plinear);
    EXPECT_EQ(spectral_data.progress(), 1.0);
    CmpVectors<double>(MeanValues(spectral_data), PlinearMeanProfile(0, 0, 3, 3), 1e-6);

    ASSERT_TRUE(SetBox(4, 4, 7, 7));
    ASSERT_TRUE(GetProfile(spectral_data));
    EXPECT_EQ(spectral_data.progress(), 1.0);
    CmpVectors<double>(MeanValues(spectral_data), PlinearMeanProfile(4, 4, 7, 7), 1e-6);
}

// A point reads its Q and U pixels through the loader, and combines them. The statistics are those of the combined
// pixel. casacore image statistics would combine each statistic instead, with a NumPixels of sqrt(2).
TEST_P(ComputedStokesSpectralProfileTest, PlinearProfileOfAPoint) {
    ASSERT_TRUE(SetRegion(_region_handler, _file_id, _region_id, {2.0, 3.0}, _csys, false));
    CARTA::SetSpectralRequirements_SpectralConfig config;
    config.set_coordinate("Plinearz");
    for (auto stat : {CARTA::StatsType::Mean, CARTA::StatsType::NumPixels, CARTA::StatsType::SumSq}) {
        config.add_stats_types(stat);
    }
    ASSERT_TRUE(_region_handler.SetSpectralRequirements(_region_id, _file_id, _frame, {config}));
    CARTA::SpectralProfileData spectral_data;
    ASSERT_TRUE(GetProfile(spectral_data));
    EXPECT_EQ(spectral_data.stokes(), CARTA::PolarizationType::Plinear);
    EXPECT_EQ(spectral_data.progress(), 1.0);
    const auto plinear = PlinearMeanProfile(2, 3, 2, 3);
    CmpVectors<double>(MeanValues(spectral_data), plinear, 1e-6);
    std::map<CARTA::StatsType, std::vector<double>> profiles;
    for (const auto& profile : spectral_data.profiles()) {
        profiles[profile.stats_type()] = GetSpectralProfileValues<double>(profile);
    }
    ASSERT_EQ(profiles[CARTA::StatsType::NumPixels].size(), plinear.size());
    ASSERT_EQ(profiles[CARTA::StatsType::SumSq].size(), plinear.size());
    for (size_t z = 0; z < plinear.size(); ++z) {
        EXPECT_EQ(profiles[CARTA::StatsType::NumPixels][z], 1.0) << "channel " << z;
        ExpectRelativelyNear(profiles[CARTA::StatsType::SumSq][z], plinear[z] * plinear[z], 1e-6, fmt::format("channel {}", z));
    }
}

INSTANTIATE_TEST_SUITE_P(RegionSpectralProfileTest, ComputedStokesSpectralProfileTest, ::testing::Values("fits", "hdf5"),
    [](const ::testing::TestParamInfo<std::string>& info) { return info.param; });

// The same 4 x 4 box of the same image, in FITS and in HDF5, with the unit and beam of the test parameter.
// The gzip copy of the FITS image goes through casacore. The HDF5 image, which has swizzled data, and the FITS image
// go through their loaders.
class FluxDensitySpectralProfileTest : public RegionSpectralProfileTest, public ::testing::WithParamInterface<FluxDensityCase> {
public:
    static std::map<CARTA::StatsType, std::vector<double>> Profiles(const fs::path& image_path) {
        std::map<CARTA::StatsType, std::vector<double>> profiles;
        // Box with corners (2, 2) and (5, 5)
        std::vector<float> points = {2, 2, 2, 5, 5, 5, 5, 2};
        CARTA::SpectralProfileData spectral_data;
        EXPECT_TRUE(SpectralProfile(image_path, points, spectral_data));
        for (const auto& profile : spectral_data.profiles()) {
            profiles[profile.stats_type()] = GetSpectralProfileValues<double>(profile);
        }
        return profiles;
    }
};

TEST_P(FluxDensitySpectralProfileTest, HDF5MatchesFITS) {
    auto [unit, has_beam, flux_per_sum] = GetParam();
    bool has_flux = std::isfinite(flux_per_sum);
    auto fits_path = CopyImageWithUnit(FitsImages() / "noise_iquv.fits", unit, has_beam);
    auto hdf5_path = CopyImageWithUnit(Hdf5Images() / "noise_iquv.hdf5", unit, has_beam);

    auto fits_loader_path = fits_path;
    fits_path = CopyFitsAsGzip(fits_path);

    // The HDF5 image and the FITS image read the profile of a 4 x 4 box through the loader. The gzip copy does not.
    auto hdf5_frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(hdf5_path), "0");
    ASSERT_TRUE(hdf5_frame->UseLoaderSpectralData(casacore::IPosition(2, 4, 4)));
    auto fits_loader_frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(fits_loader_path), "0");
    ASSERT_TRUE(fits_loader_frame->UseLoaderSpectralData(casacore::IPosition(2, 4, 4)));
    auto fits_frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(fits_path), "0");
    ASSERT_FALSE(fits_frame->UseLoaderSpectralData(casacore::IPosition(2, 4, 4)));

    auto fits_profiles = Profiles(fits_path);
    auto hdf5_profiles = Profiles(hdf5_path);
    auto fits_loader_profiles = Profiles(fits_loader_path);
    ASSERT_TRUE(fits_loader_profiles.count(CARTA::StatsType::Sum));
    ASSERT_TRUE(fits_loader_profiles.count(CARTA::StatsType::FluxDensity));
    auto fits_loader_sum = fits_loader_profiles.at(CARTA::StatsType::Sum);
    auto fits_loader_flux = fits_loader_profiles.at(CARTA::StatsType::FluxDensity);
    ASSERT_EQ(fits_loader_sum.size(), 5);
    ASSERT_EQ(fits_loader_flux.size(), 5);
    for (auto stats_type : {CARTA::StatsType::Sum, CARTA::StatsType::FluxDensity}) {
        ASSERT_TRUE(fits_profiles.count(stats_type)) << "FITS profile " << stats_type;
        ASSERT_TRUE(hdf5_profiles.count(stats_type)) << "HDF5 profile " << stats_type;
    }
    auto fits_sum = fits_profiles.at(CARTA::StatsType::Sum);
    auto hdf5_sum = hdf5_profiles.at(CARTA::StatsType::Sum);
    auto fits_flux = fits_profiles.at(CARTA::StatsType::FluxDensity);
    auto hdf5_flux = hdf5_profiles.at(CARTA::StatsType::FluxDensity);
    ASSERT_EQ(fits_flux.size(), 5);
    ASSERT_EQ(hdf5_flux.size(), fits_flux.size());
    ASSERT_EQ(fits_sum.size(), fits_flux.size());
    ASSERT_EQ(hdf5_sum.size(), fits_flux.size());

    for (size_t z = 0; z < fits_flux.size(); ++z) {
        auto channel = fmt::format("channel {}", z);
        ExpectRelativelyNear(hdf5_sum[z], fits_sum[z], 1e-6, channel);
        ExpectRelativelyNear(fits_loader_sum[z], fits_sum[z], 1e-12, channel + ", FITS loader");
        if (has_flux) {
            ExpectRelativelyNear(fits_loader_flux[z], fits_flux[z], 1e-12, channel + ", FITS loader");
            // Each format against the expected conversion, and against each other
            ExpectRelativelyNear(fits_flux[z], fits_sum[z] * flux_per_sum, 1e-6, channel + ", FITS");
            ExpectRelativelyNear(hdf5_flux[z], hdf5_sum[z] * flux_per_sum, 1e-6, channel + ", HDF5");
            ExpectRelativelyNear(hdf5_flux[z], fits_flux[z], 1e-6, channel);
        } else {
            EXPECT_TRUE(std::isnan(fits_flux[z])) << channel;
            EXPECT_TRUE(std::isnan(fits_loader_flux[z])) << channel << ", FITS loader";
            EXPECT_TRUE(std::isnan(hdf5_flux[z])) << channel << ", value " << hdf5_flux[z];
        }
    }
}

INSTANTIATE_TEST_SUITE_P(
    RegionSpectralProfileTest, FluxDensitySpectralProfileTest, ::testing::ValuesIn(FluxDensityCases()), FluxDensityCaseName);

// A point region on an infinite pixel has the pixel value, as the cursor spectral profile has. The HDF5 image reads
// the point through its swizzled data.
TEST_F(RegionSpectralProfileTest, APointOnAnInfinitePixelHasTheCursorValue) {
    auto image_path = TestRoot() / "data" / "generated" / "noise_iquv_infinite.hdf5";
    fs::remove(image_path);
    fs::copy_file(Hdf5Images() / "noise_iquv.hdf5", image_path);
    {
        // Pixel (3, 7) of channel 1 of Stokes I is +inf in both copies of the pixels
        H5::H5File file(image_path.string(), H5F_ACC_RDWR);
        const float infinity = std::numeric_limits<float>::infinity();
        auto write = [&](const std::string& name, std::vector<hsize_t> start) {
            auto dataset = file.openDataSet(name);
            auto space = dataset.getSpace();
            std::vector<hsize_t> count(start.size(), 1);
            space.selectHyperslab(H5S_SELECT_SET, count.data(), start.data());
            hsize_t one(1);
            H5::DataSpace memory(1, &one);
            dataset.write(&infinity, H5::PredType::NATIVE_FLOAT, memory, space);
        };
        write("0/DATA", {0, 1, 7, 3});
        write("0/PermutedData/ZYXW", {0, 3, 7, 1});
    }

    auto frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(image_path), "0");
    ASSERT_TRUE(frame->UseLoaderSpectralData(casacore::IPosition(2, 1, 1)));
    std::vector<float> cursor;
    auto point = Message::Point(3, 7);
    ASSERT_TRUE(frame->GetLoaderPointSpectralData(cursor, 0, point, {}));
    ASSERT_EQ(cursor.size(), frame->Depth());
    ASSERT_EQ(cursor[1], std::numeric_limits<float>::infinity());

    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, {3.0, 7.0}, frame->CoordinateSystem(), false));
    CARTA::SetSpectralRequirements_SpectralConfig config;
    config.set_coordinate("z");
    for (auto stat : {CARTA::StatsType::Sum, CARTA::StatsType::NumPixels, CARTA::StatsType::NanCount}) {
        config.add_stats_types(stat);
    }
    ASSERT_TRUE(region_handler.SetSpectralRequirements(region_id, file_id, frame, {config}));
    std::map<CARTA::StatsType, std::vector<double>> profiles;
    ASSERT_TRUE(region_handler.FillSpectralProfileData(
        [&](CARTA::SpectralProfileData data) {
            if (data.progress() >= 1.0) {
                for (auto& profile : data.profiles()) {
                    profiles[profile.stats_type()] = GetSpectralProfileValues<double>(profile);
                }
            }
        },
        region_id, file_id, false));

    ASSERT_EQ(profiles[CARTA::StatsType::Sum].size(), cursor.size());
    for (size_t z = 0; z < cursor.size(); ++z) {
        EXPECT_EQ(profiles[CARTA::StatsType::Sum][z], cursor[z]) << "channel " << z;
        EXPECT_EQ(profiles[CARTA::StatsType::NumPixels][z], 1.0) << "channel " << z;
        EXPECT_EQ(profiles[CARTA::StatsType::NanCount][z], 0.0) << "channel " << z;
    }
}

namespace {
// A FITS loader that tells how many regions it keeps profiles of
class CountingFitsLoader : public carta::FitsLoader {
public:
    using carta::FitsLoader::FitsLoader;
    std::size_t Paces() {
        return _region_spectral_paces.Count();
    }
    // Whether the region's pace is of the profile at `origin`
    bool PaceIsAt(int region_id, const casacore::IPosition& origin, const casacore::Array<casacore::Bool>& mask, const AxisRange& range) {
        return _region_spectral_paces.Of(region_id)->IsOf(carta::RegionSpectralKey(origin, mask.shape(), range), mask);
    }
    void ReadFor(std::chrono::milliseconds time) {
        _region_spectral_time = time;
    }
};

// The Sum, NumPixels, Min and Max of each channel of a box of the image, from slices that casacore reads
std::map<CARTA::StatsType, std::vector<double>> SliceStats(
    Frame& frame, carta::FileLoader& loader, const casacore::IPosition& origin, const casacore::Array<casacore::Bool>& mask) {
    std::map<CARTA::StatsType, std::vector<double>> stats;
    const int width = mask.shape()(0), height = mask.shape()(1);
    for (int z = 0; z < frame.Depth(); ++z) {
        auto slicer = frame.GetImageSlicer(
            AxisRange(origin(0), origin(0) + width - 1), AxisRange(origin(1), origin(1) + height - 1), AxisRange(z), 0);
        std::vector<float> pixels(slicer.slicer.length().product());
        casacore::Array<float> tmp(slicer.slicer.length(), pixels.data(), casacore::StorageInitPolicy::SHARE);
        tmp = loader.GetImage()->getSlice(slicer.slicer);
        double sum(0), n(0), lowest(std::numeric_limits<double>::max()), highest(std::numeric_limits<double>::lowest());
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const float pixel = pixels[x + y * width];
                if (mask(casacore::IPosition(2, x, y)) && std::isfinite(pixel)) {
                    sum += pixel;
                    ++n;
                    lowest = std::min(lowest, (double)pixel);
                    highest = std::max(highest, (double)pixel);
                }
            }
        }
        stats[CARTA::StatsType::Sum].push_back(sum);
        stats[CARTA::StatsType::NumPixels].push_back(n);
        stats[CARTA::StatsType::Min].push_back(lowest);
        stats[CARTA::StatsType::Max].push_back(highest);
    }
    return stats;
}
} // namespace

// A region as wide as the image reads its rows in parts too
TEST_F(RegionSpectralProfileTest, FullWidthFitsRegionMatchesImageSlices) {
    auto path = CopyFitsWithShape(FitsImages() / "noise_3d.fits", 12, 9, 4);
    auto loader = std::make_shared<CountingFitsLoader>(path.string());
    auto frame = std::make_shared<Frame>(0, loader, "0");
    ASSERT_TRUE(frame->IsValid());
    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, 12, 5), true);
    mask(casacore::IPosition(2, 0, 0)) = false;
    mask(casacore::IPosition(2, 11, 4)) = false;
    const casacore::ArrayLattice<casacore::Bool> lattice(mask);
    const casacore::IPosition origin(2, 0, 2);
    std::mutex image_mutex;
    std::map<CARTA::StatsType, std::vector<double>> profile;
    float progress = 0.0;
    ASSERT_TRUE(loader->GetRegionSpectralData(1, AxisRange(0, 3), 0, lattice, origin, image_mutex, profile, progress, {}));
    ASSERT_EQ(progress, 1.0f);

    auto expected = SliceStats(*frame, *loader, origin, mask);
    for (auto stat : {CARTA::StatsType::Sum, CARTA::StatsType::NumPixels, CARTA::StatsType::Min, CARTA::StatsType::Max}) {
        ASSERT_EQ(profile[stat].size(), 4) << stat;
        for (size_t z = 0; z < 4; ++z) {
            EXPECT_NEAR(profile[stat][z], expected[stat][z], 1e-9) << "stat " << stat << " channel " << z;
        }
    }
}

// A read that stops at its time limit keeps the channels read, and the next calls continue from there
TEST_F(RegionSpectralProfileTest, FitsRegionProfileContinuesInLaterCalls) {
    auto path = CopyFitsWithShape(FitsImages() / "noise_3d.fits", 8, 8, 10000);
    auto loader = std::make_shared<CountingFitsLoader>(path.string());
    auto frame = std::make_shared<Frame>(0, loader, "0");
    ASSERT_TRUE(frame->IsValid());
    loader->ReadFor(std::chrono::milliseconds(0));
    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, 4, 4), true);
    const casacore::ArrayLattice<casacore::Bool> lattice(mask);
    const casacore::IPosition origin(2, 1, 1);
    const AxisRange range(0, 9999);
    std::mutex image_mutex;

    std::vector<float> progresses;
    std::map<CARTA::StatsType, std::vector<double>> profile;
    float progress = 0.0;
    while (progress < 1.0f && progresses.size() < 100) {
        ASSERT_TRUE(loader->GetRegionSpectralData(2, range, 0, lattice, origin, image_mutex, profile, progress, {}));
        if (progress < 1.0f) {
            // The channels not read yet are NaN
            const auto& sums = profile[CARTA::StatsType::Sum];
            const size_t read = progress * 10000 + 0.5;
            ASSERT_EQ(sums.size(), 10000);
            EXPECT_FALSE(std::isnan(sums[read - 1]));
            EXPECT_TRUE(std::isnan(sums[read]));
        }
        progresses.push_back(progress);
    }
    ASSERT_GE(progresses.size(), 2);
    EXPECT_TRUE(std::is_sorted(progresses.begin(), progresses.end()));
    EXPECT_EQ(progresses.back(), 1.0f);

    auto expected = SliceStats(*frame, *loader, origin, mask);
    for (auto stat : {CARTA::StatsType::Sum, CARTA::StatsType::NumPixels, CARTA::StatsType::Min, CARTA::StatsType::Max}) {
        ASSERT_EQ(profile[stat].size(), 10000) << stat;
        for (size_t z = 0; z < 10000; ++z) {
            ASSERT_NEAR(profile[stat][z], expected[stat][z], 1e-9) << "stat " << stat << " channel " << z;
        }
    }
}

// The statistics of a region whose pixels have a large mean and a small spread, against sums in long double.
// A one-pass formula for the spread would lose most of its digits here.
TEST_F(RegionSpectralProfileTest, FitsRegionStatsKeepASmallSpreadAboutALargeMean) {
    const int width(37), height(29), depth(3);
    std::vector<float> pixels((size_t)width * height * depth);
    for (size_t i = 0; i < pixels.size(); ++i) {
        // A mean of 10000, a spread of about 0.3, and an outlier in channel 2
        pixels[i] = 10000.0f + 0.001f * (float)((i * 7919) % 601);
    }
    pixels[2 * width * height + 5 * width + 6] = -2.5e5f;
    auto path = TestRoot() / "data" / "generated" / "large_mean.fits";
    fs::remove(path);
    fitsfile* fptr(nullptr);
    int status(0);
    long naxes[3] = {width, height, depth};
    fits_create_diskfile(&fptr, path.c_str(), &status);
    fits_create_img(fptr, FLOAT_IMG, 3, naxes, &status);
    fits_write_img(fptr, TFLOAT, 1, pixels.size(), pixels.data(), &status);
    int close_status(0);
    if (fptr) {
        fits_close_file(fptr, &close_status);
    }
    ASSERT_EQ(status, 0);

    auto loader = std::make_shared<CountingFitsLoader>(path.string());
    auto frame = std::make_shared<Frame>(0, loader, "0");
    ASSERT_TRUE(frame->IsValid());
    // A mask with holes, which leaves out some pixels at the ends and inside each row
    const casacore::IPosition origin(2, 2, 1), shape(2, 33, 25);
    casacore::Array<casacore::Bool> mask(shape, false);
    for (int y = 0; y < shape(1); ++y) {
        for (int x = y % 3; x < shape(0) - (y % 5); ++x) {
            mask(casacore::IPosition(2, x, y)) = ((x + y) % 11) != 0;
        }
    }
    const casacore::ArrayLattice<casacore::Bool> lattice(mask);
    std::mutex image_mutex;
    std::map<CARTA::StatsType, std::vector<double>> profile;
    float progress = 0.0;
    ASSERT_TRUE(loader->GetRegionSpectralData(4, AxisRange(0, depth - 1), 0, lattice, origin, image_mutex, profile, progress, {}));
    ASSERT_EQ(progress, 1.0f);

    for (int z = 0; z < depth; ++z) {
        long double n(0), sum(0), sum_sq(0);
        float lowest(std::numeric_limits<float>::max()), highest(std::numeric_limits<float>::lowest());
        std::vector<float> values;
        for (int y = 0; y < shape(1); ++y) {
            for (int x = 0; x < shape(0); ++x) {
                if (mask(casacore::IPosition(2, x, y))) {
                    const float value = pixels[(size_t)z * width * height + (size_t)(origin(1) + y) * width + origin(0) + x];
                    values.push_back(value);
                    ++n;
                    sum += value;
                    sum_sq += (long double)value * value;
                    lowest = std::min(lowest, value);
                    highest = std::max(highest, value);
                }
            }
        }
        const long double mean = sum / n;
        long double sum_sq_dev(0);
        for (float value : values) {
            sum_sq_dev += (value - mean) * (value - mean);
        }
        const auto where = fmt::format("channel {}", z);
        EXPECT_EQ(profile[CARTA::StatsType::NumPixels][z], (double)n) << where;
        EXPECT_EQ(profile[CARTA::StatsType::Min][z], lowest) << where;
        EXPECT_EQ(profile[CARTA::StatsType::Max][z], highest) << where;
        ExpectRelativelyNear(profile[CARTA::StatsType::Sum][z], (double)sum, 1e-14, where + " Sum");
        ExpectRelativelyNear(profile[CARTA::StatsType::SumSq][z], (double)sum_sq, 1e-14, where + " SumSq");
        ExpectRelativelyNear(profile[CARTA::StatsType::Sigma][z], (double)std::sqrt(sum_sq_dev / (n - 1)), 1e-12, where + " Sigma");
    }
}

// The spread is summed about the first pixel. Sigma stays precise when that pixel is far from 12800 others.
TEST_F(RegionSpectralProfileTest, FitsRegionSigmaWithAFarFirstPixel) {
    const int width(128), height(100);
    std::vector<float> pixels((size_t)width * height);
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = 10000.0f + 0.001f * (float)((i * 7919) % 601);
    }
    pixels[0] = 10200.0f;
    auto path = TestRoot() / "data" / "generated" / "far_first_pixel.fits";
    fs::remove(path);
    fitsfile* fptr(nullptr);
    int status(0);
    long naxes[3] = {width, height, 1};
    fits_create_diskfile(&fptr, path.c_str(), &status);
    fits_create_img(fptr, FLOAT_IMG, 3, naxes, &status);
    fits_write_img(fptr, TFLOAT, 1, pixels.size(), pixels.data(), &status);
    int close_status(0);
    if (fptr) {
        fits_close_file(fptr, &close_status);
    }
    ASSERT_EQ(status, 0);

    auto loader = std::make_shared<CountingFitsLoader>(path.string());
    auto frame = std::make_shared<Frame>(0, loader, "0");
    ASSERT_TRUE(frame->IsValid());
    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, width, height), true);
    const casacore::ArrayLattice<casacore::Bool> lattice(mask);
    std::mutex image_mutex;
    std::map<CARTA::StatsType, std::vector<double>> profile;
    float progress = 0.0;
    ASSERT_TRUE(
        loader->GetRegionSpectralData(6, AxisRange(0, 0), 0, lattice, casacore::IPosition(2, 0, 0), image_mutex, profile, progress, {}));

    long double sum(0);
    for (float value : pixels) {
        sum += value;
    }
    const long double mean = sum / pixels.size();
    long double sum_sq_dev(0);
    for (float value : pixels) {
        sum_sq_dev += (value - mean) * (value - mean);
    }
    ExpectRelativelyNear(profile[CARTA::StatsType::Sigma][0], (double)std::sqrt(sum_sq_dev / (pixels.size() - 1)), 1e-12, "Sigma");
}

// A FITS image with a beam for each channel and each stokes, in the BEAMS table that casacore writes
TEST_F(RegionSpectralProfileTest, FitsRegionFluxDensityWithABeamPerStokes) {
    const int width(8), height(8), depth(3), num_stokes(2);
    auto path = TestRoot() / "data" / "generated" / "beam_per_stokes.fits";
    fs::create_directory(path.parent_path());
    fs::remove(path);
    fitsfile* fptr(nullptr);
    int status(0);
    long naxes[4] = {width, height, depth, num_stokes};
    fits_create_diskfile(&fptr, path.c_str(), &status);
    fits_create_img(fptr, FLOAT_IMG, 4, naxes, &status);
    std::vector<float> pixels((size_t)width * height * depth * num_stokes);
    for (size_t i = 0; i < pixels.size(); ++i) {
        pixels[i] = 1.0f + (float)(i % 37);
    }
    fits_write_img(fptr, TFLOAT, 1, pixels.size(), pixels.data(), &status);
    const std::vector<std::tuple<std::string, std::string, double>> cards = {{"CTYPE1", "RA---SIN", 0}, {"CTYPE2", "DEC--SIN", 0},
        {"CTYPE3", "FREQ", 0}, {"CTYPE4", "STOKES", 0}, {"CUNIT1", "deg", 0}, {"CUNIT2", "deg", 0}, {"CUNIT3", "Hz", 0},
        {"BUNIT", "Jy/beam", 0}, {"CDELT1", "", -1.0 / 3600}, {"CDELT2", "", 1.0 / 3600}, {"CDELT3", "", 1e6}, {"CDELT4", "", 1},
        {"CRVAL3", "", 1e9}, {"CRVAL4", "", 1}, {"CRPIX1", "", 4}, {"CRPIX2", "", 4}, {"CRPIX3", "", 1}, {"CRPIX4", "", 1}};
    for (const auto& [key, text, number] : cards) {
        if (!text.empty()) {
            fits_update_key(fptr, TSTRING, key.c_str(), (void*)text.c_str(), nullptr, &status);
        } else {
            double value = number;
            fits_update_key(fptr, TDOUBLE, key.c_str(), &value, nullptr, &status);
        }
    }
    int casa_multiple_beams(1);
    fits_update_key(fptr, TLOGICAL, "CASAMBM", &casa_multiple_beams, nullptr, &status);
    char* names[] = {(char*)"BMAJ", (char*)"BMIN", (char*)"BPA", (char*)"CHAN", (char*)"POL"};
    char* forms[] = {(char*)"1E", (char*)"1E", (char*)"1E", (char*)"1J", (char*)"1J"};
    char* units[] = {(char*)"arcsec", (char*)"arcsec", (char*)"deg", (char*)"", (char*)""};
    fits_create_tbl(fptr, BINARY_TBL, 0, 5, names, forms, units, "BEAMS", &status);
    int nchan(depth), npol(num_stokes);
    fits_update_key(fptr, TINT, "NCHAN", &nchan, nullptr, &status);
    fits_update_key(fptr, TINT, "NPOL", &npol, nullptr, &status);
    // The major axis grows with the channel, and the second stokes has twice the first's
    for (int pol = 0, row = 1; pol < num_stokes; ++pol) {
        for (int chan = 0; chan < depth; ++chan, ++row) {
            float major = (3.0f + chan) * (1 + pol), minor = 2.0f, angle = 0.0f;
            fits_write_col(fptr, TFLOAT, 1, row, 1, 1, &major, &status);
            fits_write_col(fptr, TFLOAT, 2, row, 1, 1, &minor, &status);
            fits_write_col(fptr, TFLOAT, 3, row, 1, 1, &angle, &status);
            fits_write_col(fptr, TINT, 4, row, 1, 1, &chan, &status);
            fits_write_col(fptr, TINT, 5, row, 1, 1, &pol, &status);
        }
    }
    int close_status(0);
    if (fptr) {
        fits_close_file(fptr, &close_status);
    }
    ASSERT_EQ(status, 0);

    auto loader = carta::FileLoader::GetLoader(path);
    auto frame = std::make_shared<Frame>(0, loader, "0");
    ASSERT_TRUE(frame->IsValid());
    ASSERT_EQ(loader->GetImage()->imageInfo().getBeamSet().nstokes(), num_stokes);
    ASSERT_TRUE(frame->UseLoaderSpectralData(casacore::IPosition(2, 4, 4)));

    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, 4, 3), true);
    const casacore::ArrayLattice<casacore::Bool> lattice(mask);
    std::mutex image_mutex;
    for (int stokes = 0; stokes < num_stokes; ++stokes) {
        std::map<CARTA::StatsType, std::vector<double>> profile;
        float progress = 0.0;
        ASSERT_TRUE(loader->GetRegionSpectralData(
            stokes, AxisRange(0, depth - 1), stokes, lattice, casacore::IPosition(2, 2, 3), image_mutex, profile, progress, {}));
        ASSERT_EQ(progress, 1.0f);
        for (int z = 0; z < depth; ++z) {
            // Jy/beam to Jy: the sum over the beam area in pixels of 1 arcsec^2
            const double beam_pixels = M_PI / (4 * std::log(2.0)) * (3.0 + z) * (1 + stokes) * 2.0;
            const auto where = fmt::format("stokes {} channel {}", stokes, z);
            ExpectRelativelyNear(profile[CARTA::StatsType::FluxDensity][z], profile[CARTA::StatsType::Sum][z] / beam_pixels, 1e-6, where);
        }
    }
}

// The square of 0.0012692455 as a float is not the square as a double, so its RMS would differ from the pixel value
TEST_F(RegionSpectralProfileTest, FitsRegionOfOnePixelSquaresAsDoubles) {
    const int width(4), height(4), depth(3);
    std::vector<float> pixels((size_t)width * height * depth, 1.0f);
    for (int z = 0; z < depth; ++z) {
        pixels[(size_t)z * width * height + 2 * width + 1] = 0.0012692455f * (1 + z);
    }
    auto path = TestRoot() / "data" / "generated" / "one_pixel_region.fits";
    fs::create_directory(path.parent_path());
    fs::remove(path);
    fitsfile* fptr(nullptr);
    int status(0);
    long naxes[3] = {width, height, depth};
    fits_create_diskfile(&fptr, path.c_str(), &status);
    fits_create_img(fptr, FLOAT_IMG, 3, naxes, &status);
    fits_write_img(fptr, TFLOAT, 1, pixels.size(), pixels.data(), &status);
    int close_status(0);
    if (fptr) {
        fits_close_file(fptr, &close_status);
    }
    ASSERT_EQ(status, 0);

    auto loader = carta::FileLoader::GetLoader(path);
    auto frame = std::make_shared<Frame>(0, loader, "0");
    ASSERT_TRUE(frame->IsValid());
    ASSERT_TRUE(frame->UseLoaderSpectralData(casacore::IPosition(2, 1, 1)));

    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, 1, 1), true);
    const casacore::ArrayLattice<casacore::Bool> lattice(mask);
    std::mutex image_mutex;
    std::map<CARTA::StatsType, std::vector<double>> profile;
    float progress = 0.0;
    ASSERT_TRUE(loader->GetRegionSpectralData(
        7, AxisRange(0, depth - 1), 0, lattice, casacore::IPosition(2, 1, 2), image_mutex, profile, progress, {}));
    for (int z = 0; z < depth; ++z) {
        const double value = 0.0012692455f * (1 + z);
        EXPECT_EQ(profile[CARTA::StatsType::NumPixels][z], 1) << "channel " << z;
        EXPECT_EQ(profile[CARTA::StatsType::RMS][z], value) << "channel " << z;
        EXPECT_EQ(profile[CARTA::StatsType::SumSq][z], value * value) << "channel " << z;
    }
}

// The loader sums 64-bit pixels as floats, as casacore does. 1 + 2^-26 is not a float, and becomes 1.
TEST_F(RegionSpectralProfileTest, FitsRegionSumsDoublePixelsAsFloats) {
    auto path = TestRoot() / "data" / "generated" / "double_region.fits";
    fs::remove(path);
    fitsfile* fptr(nullptr);
    int status(0);
    long naxes[3] = {2, 2, 1};
    std::vector<double> pixels = {1.0 + std::ldexp(1.0, -26), -1, 3, 0.5};
    fits_create_diskfile(&fptr, path.c_str(), &status);
    fits_create_img(fptr, DOUBLE_IMG, 3, naxes, &status);
    fits_write_img(fptr, TDOUBLE, 1, pixels.size(), pixels.data(), &status);
    int close_status(0);
    if (fptr) {
        fits_close_file(fptr, &close_status);
    }
    ASSERT_EQ(status, 0);

    auto loader = std::make_shared<CountingFitsLoader>(path.string());
    auto frame = std::make_shared<Frame>(0, loader, "0");
    ASSERT_TRUE(frame->IsValid());
    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, 2, 2), true);
    const casacore::ArrayLattice<casacore::Bool> lattice(mask);
    std::mutex image_mutex;
    std::map<CARTA::StatsType, std::vector<double>> profile;
    float progress = 0.0;
    ASSERT_TRUE(
        loader->GetRegionSpectralData(3, AxisRange(0, 0), 0, lattice, casacore::IPosition(2, 0, 0), image_mutex, profile, progress, {}));
    ASSERT_EQ(profile[CARTA::StatsType::Sum].size(), 1);
    EXPECT_EQ(profile[CARTA::StatsType::Sum][0], 3.5);
    EXPECT_EQ(profile[CARTA::StatsType::Max][0], 3.0);
}

// A call that is no longer wanted, such as one for the region before an edit, keeps the region's FITS profile
TEST_F(RegionSpectralProfileTest, AnUnwantedCallKeepsTheRegionsFitsProfile) {
    auto loader = std::make_shared<CountingFitsLoader>((FitsImages() / "noise_3d.fits").string());
    auto frame = std::make_shared<Frame>(0, loader, "0");
    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, 4, 4), true);
    const casacore::ArrayLattice<casacore::Bool> lattice(mask);
    const casacore::IPosition origin(2, 1, 1);
    const AxisRange range(0, frame->Depth() - 1);
    std::mutex image_mutex;
    std::map<CARTA::StatsType, std::vector<double>> profile;
    float progress = 0.0;
    ASSERT_TRUE(loader->GetRegionSpectralData(5, range, 0, lattice, origin, image_mutex, profile, progress, {}));
    ASSERT_EQ(progress, 1.0f);

    // The same region at another place, as before the edit
    std::map<CARTA::StatsType, std::vector<double>> stale;
    EXPECT_FALSE(loader->GetRegionSpectralData(
        5, range, 0, lattice, casacore::IPosition(2, 0, 0), image_mutex, stale, progress, [] { return false; }));
    EXPECT_TRUE(loader->PaceIsAt(5, origin, mask, range));
}

// The FITS loader frees the profiles of a removed region, and of all regions
TEST_F(RegionSpectralProfileTest, RemovingARegionFreesItsFitsProfiles) {
    auto loader = std::make_shared<CountingFitsLoader>((FitsImages() / "noise_3d.fits").string());
    auto frame = std::make_shared<Frame>(0, loader, "0");
    ASSERT_TRUE(frame->UseLoaderSpectralData(casacore::IPosition(2, 8, 8)));
    carta::RegionHandler region_handler;
    auto spectral_req_message = SetSpectralRequirements(0, 0, "z");
    std::vector<CARTA::SetSpectralRequirements_SpectralConfig> spectral_requirements = {
        spectral_req_message.spectral_profiles().begin(), spectral_req_message.spectral_profiles().end()};
    std::vector<int> regions;
    for (int i = 0; i < 3; ++i) {
        int region_id(-1);
        ASSERT_TRUE(SetRegion(region_handler, 0, region_id, {1, 1, 8, 2, 6, 8, 2, 6}, frame->CoordinateSystem(), false));
        ASSERT_TRUE(region_handler.SetSpectralRequirements(region_id, 0, frame, spectral_requirements));
        CARTA::SpectralProfileData profile;
        ASSERT_TRUE(region_handler.FillSpectralProfileData([&](CARTA::SpectralProfileData data) { profile = data; }, region_id, 0, false));
        EXPECT_EQ(profile.progress(), 1.0);
        regions.push_back(region_id);
    }
    EXPECT_EQ(loader->Paces(), 3);
    region_handler.RemoveRegion(regions[0]);
    EXPECT_EQ(loader->Paces(), 2);
    region_handler.RemoveRegion(ALL_REGIONS);
    EXPECT_EQ(loader->Paces(), 0);
}

// Image in memory which takes `delay_ms` to read each channel, so that a small image has partial spectral profiles
class SlowImage : public casacore::TempImage<float> {
public:
    SlowImage(const casacore::IPosition& shape, const casacore::CoordinateSystem& csys) : casacore::TempImage<float>(shape, csys) {}

    casacore::ImageInterface<float>* cloneII() const override {
        return new SlowImage(*this);
    }

    casacore::Bool doGetSlice(casacore::Array<float>& buffer, const casacore::Slicer& slicer) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms * slicer.length()(2)));
        return casacore::TempImage<float>::doGetSlice(buffer, slicer);
    }

    static inline std::atomic<int> delay_ms = 0;
};

// Writes a 30x10 HDF5 image with 5 channels, Stokes I, Q, U and V, and swizzled data. The loader reads a region this wide in 3 steps.
static fs::path WideSwizzledImage() {
    constexpr hsize_t width(30), height(10), depth(5), num_stokes(4);
    auto path = TestRoot() / "data" / "generated" / "wide_swizzled.hdf5";
    // Use the header of a small image
    fs::copy_file(Hdf5Images() / "noise_iquv.hdf5", path, fs::copy_options::overwrite_existing);

    std::vector<float> data(num_stokes * depth * height * width), swizzled_data(data.size());
    std::mt19937 generator(1);
    std::normal_distribution<float> normal(0.0, 1.0);
    size_t i(0);
    for (size_t stokes = 0; stokes < num_stokes; ++stokes) {
        for (size_t z = 0; z < depth; ++z) {
            for (size_t y = 0; y < height; ++y) {
                for (size_t x = 0; x < width; ++x) {
                    data[i] = normal(generator);
                    swizzled_data[((stokes * width + x) * height + y) * depth + z] = data[i++];
                }
            }
        }
    }

    H5::H5File file(path, H5F_ACC_RDWR);
    auto group = file.openGroup("0");
    for (auto name : {"DATA", "PermutedData", "Statistics", "SwizzledData"}) {
        group.unlink(name);
    }
    std::vector<std::pair<std::string, int64_t>> axes = {{"NAXIS1", width}, {"NAXIS2", height}, {"NAXIS3", depth}};
    for (auto& [key, value] : axes) {
        group.openAttribute(key).write(H5::PredType::NATIVE_INT64, &value);
    }
    hsize_t dims[] = {num_stokes, depth, height, width};
    group.createDataSet("DATA", H5::PredType::IEEE_F32LE, H5::DataSpace(4, dims)).write(data.data(), H5::PredType::NATIVE_FLOAT);

    hsize_t swizzled_dims[] = {num_stokes, width, height, depth};
    hsize_t chunk_dims[] = {1, 1, height, depth};
    H5::DSetCreatPropList properties;
    properties.setChunk(4, chunk_dims);
    properties.setFletcher32(); // so that reading a damaged chunk fails
    auto swizzled_group = group.createGroup("SwizzledData");
    auto dataset = swizzled_group.createDataSet("ZYXW", H5::PredType::IEEE_F32LE, H5::DataSpace(4, swizzled_dims), properties);
    dataset.write(swizzled_data.data(), H5::PredType::NATIVE_FLOAT);
    return path;
}

// The results must be those of the new region, also when it has the bounding box and the id of the old region
TEST_F(RegionSpectralProfileTest, NewRegionWithSameBoundingBox) {
    const std::vector<float> square = {0, 0, 9, 0, 9, 9, 0, 9};
    const std::vector<float> notched_square = {0, 0, 9, 0, 9, 9, 5, 3, 0, 9};
    const int file_id(0);

    for (auto& image_path : {FitsImages() / "noise_iquv.fits", Hdf5Images() / "noise_iquv.hdf5"}) {
        for (bool recreate : {false, true}) {
            // Returns the number of pixels in each channel for the last region
            auto num_pixels = [&](const std::vector<std::vector<float>>& regions) {
                std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
                carta::RegionHandler region_handler;
                int region_id(-1);
                std::vector<double> profile;
                for (auto& points : regions) {
                    if (recreate && region_id > 0) {
                        region_handler.RemoveRegion(region_id);
                        region_id = -1;
                    }
                    EXPECT_TRUE(SetRegion(region_handler, file_id, region_id, points, frame->CoordinateSystem(), false));
                    EXPECT_EQ(region_id, 1);
                    auto message = SetSpectralRequirements(file_id, region_id, "z");
                    EXPECT_TRUE(region_handler.SetSpectralRequirements(
                        region_id, file_id, frame, {message.spectral_profiles().begin(), message.spectral_profiles().end()}));
                    EXPECT_TRUE(region_handler.FillSpectralProfileData(
                        [&](CARTA::SpectralProfileData data) { profile = GetSpectralProfileValues<double>(data.profiles(0)); }, region_id,
                        file_id, true));
                }
                return profile;
            };

            auto expected = num_pixels({notched_square});
            EXPECT_LT(expected[0], 100);
            EXPECT_EQ(num_pixels({square, notched_square}), expected) << image_path << (recreate ? ", recreated" : ", moved");
        }
    }
}

TEST_F(RegionSpectralProfileTest, RegionSpectralStatsMask) {
    const casacore::IPosition origin(2, 0, 0);
    const AxisRange z_range(0, 4);
    casacore::Array<casacore::Bool> mask(casacore::IPosition(2, 3, 3), true);
    carta::FileInfo::RegionSpectralStats stats(origin, mask, z_range);
    EXPECT_EQ(stats.mask.data(), mask.data()); // not a copy
    EXPECT_TRUE(stats.IsValid(origin, mask, z_range));

    auto other_mask = mask.copy();
    EXPECT_TRUE(stats.IsValid(origin, other_mask, z_range));
    EXPECT_FALSE(stats.IsValid(origin, other_mask, AxisRange(0, 3)));
    other_mask(casacore::IPosition(2, 1, 1)) = false;
    EXPECT_FALSE(stats.IsValid(origin, other_mask, z_range));
}

// The loader keeps the mask of a region, which can be large, until the region is removed
TEST_F(RegionSpectralProfileTest, RemovedRegionReleasesHdf5Mask) {
    carta::RegionHandler region_handler;
    std::vector<std::shared_ptr<Frame>> frames;
    for (int file_id : {0, 1}) {
        frames.emplace_back(new Frame(0, carta::FileLoader::GetLoader(Hdf5Images() / "noise_iquv.hdf5"), "0"));
    }
    auto csys = frames[0]->CoordinateSystem();

    // Set a region with requirements in both images, and read its profiles with a mask that the test can check
    auto add_region = [&](casacore::Array<casacore::Bool>& mask) {
        int region_id(-1);
        EXPECT_TRUE(SetRegion(region_handler, 0, region_id, {0, 0, 2, 0, 2, 2, 0, 2}, csys, false));
        for (int file_id : {0, 1}) {
            auto message = SetSpectralRequirements(file_id, region_id, "z");
            EXPECT_TRUE(region_handler.SetSpectralRequirements(
                region_id, file_id, frames[file_id], {message.spectral_profiles().begin(), message.spectral_profiles().end()}));
            for (int stokes : {0, 1}) {
                std::map<CARTA::StatsType, std::vector<double>> results;
                float progress(0.0);
                casacore::ArrayLattice<casacore::Bool> mask_lattice(mask);
                EXPECT_TRUE(frames[file_id]->GetLoaderSpectralData(
                    region_id, AxisRange(0, 4), stokes, mask_lattice, casacore::IPosition(2, 0, 0), results, progress, {}));
            }
        }
        return region_id;
    };

    std::vector<casacore::Array<casacore::Bool>> masks;
    std::vector<int> region_ids;
    for (int i = 0; i < 3; ++i) {
        masks.emplace_back(casacore::IPosition(2, 3, 3), true);
    }
    for (auto& mask : masks) {
        ASSERT_EQ(mask.nrefs(), 1);
        region_ids.push_back(add_region(mask));
        ASSERT_EQ(mask.nrefs(), 5); // the test, and two Stokes in two images
    }

    region_handler.RemoveRegion(region_ids[0]);
    EXPECT_EQ(masks[0].nrefs(), 1);
    EXPECT_EQ(masks[1].nrefs(), 5);
    EXPECT_EQ(masks[2].nrefs(), 5);

    region_handler.RemoveRegion(ALL_REGIONS);
    EXPECT_EQ(masks[1].nrefs(), 1);
    EXPECT_EQ(masks[2].nrefs(), 1);
}

// Removing a region runs on the main thread, so it must not wait until the loader has read data for another region
TEST_F(RegionSpectralProfileTest, RemoveRegionDuringHdf5Read) {
    // A mask that stops the loader during a read, until the test continues it
    class BlockingMask : public casacore::ArrayLattice<casacore::Bool> {
    public:
        BlockingMask() : casacore::ArrayLattice<casacore::Bool>(casacore::Array<casacore::Bool>(casacore::IPosition(2, 3, 3), true)) {}
        casacore::Bool getAt(const casacore::IPosition& where) const override {
            if (!_is_reading.exchange(true)) {
                _reading.set_value();
                _continue_future.wait();
            }
            return casacore::ArrayLattice<casacore::Bool>::getAt(where);
        }
        mutable std::atomic<bool> _is_reading = false;
        mutable std::promise<void> _reading;
        std::promise<void> _continue;
        std::shared_future<void> _continue_future = _continue.get_future().share();
    };

    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(Hdf5Images() / "noise_iquv.hdf5"), "0"));
    carta::RegionHandler region_handler;
    std::vector<int> region_ids;
    for (int i = 0; i < 2; ++i) {
        int region_id(-1);
        ASSERT_TRUE(SetRegion(region_handler, 0, region_id, {0, 0, 2, 0, 2, 2, 0, 2}, frame->CoordinateSystem(), false));
        auto message = SetSpectralRequirements(0, region_id, "z");
        ASSERT_TRUE(region_handler.SetSpectralRequirements(
            region_id, 0, frame, {message.spectral_profiles().begin(), message.spectral_profiles().end()}));
        region_ids.push_back(region_id);
    }

    BlockingMask mask;
    auto read = std::async(std::launch::async, [&]() {
        std::map<CARTA::StatsType, std::vector<double>> results;
        float progress(0.0);
        return frame->GetLoaderSpectralData(region_ids[0], AxisRange(0, 4), 0, mask, casacore::IPosition(2, 0, 0), results, progress, {});
    });
    bool is_reading = mask._reading.get_future().wait_for(std::chrono::seconds(10)) == std::future_status::ready;
    auto remove = std::async(std::launch::async, [&]() { region_handler.RemoveRegion(region_ids[1]); });
    bool is_removed = remove.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    mask._continue.set_value();

    EXPECT_TRUE(is_reading);
    EXPECT_TRUE(is_removed);
    EXPECT_TRUE(read.get());
}

TEST_F(RegionSpectralProfileTest, Hdf5ProfileWithNewChannelRange) {
    Frame frame(0, carta::FileLoader::GetLoader(Hdf5Images() / "noise_iquv.hdf5"), "0");
    casacore::ArrayLattice<casacore::Bool> mask(casacore::Array<casacore::Bool>(casacore::IPosition(2, 3, 3), true));
    ASSERT_TRUE(frame.UseLoaderSpectralData(mask.shape()));

    auto get_profiles = [&](const AxisRange& z_range) {
        std::map<CARTA::StatsType, std::vector<double>> results;
        float progress(0.0);
        EXPECT_TRUE(frame.GetLoaderSpectralData(1, z_range, 0, mask, casacore::IPosition(2, 0, 0), results, progress, {}));
        EXPECT_EQ(progress, 1.0);
        return results;
    };

    int depth = frame.Depth();
    auto all_channels = get_profiles(AxisRange(0, depth - 1));
    for (auto& z_range : {AxisRange(0, 1), AxisRange(0, depth - 1), AxisRange(1, 3), AxisRange(1, 3)}) {
        for (auto& [stats_type, profile] : get_profiles(z_range)) {
            auto& expected = all_channels[stats_type];
            EXPECT_EQ(profile, std::vector<double>(expected.begin() + z_range.from, expected.begin() + z_range.to + 1))
                << CARTA::StatsType_Name(stats_type) << " of channels " << z_range.from << " to " << z_range.to;
        }
    }
}

// The last profile of a computed Stokes must use the whole region for each Stokes, also if one of them was calculated before
TEST_F(RegionSpectralProfileTest, Hdf5ComputedStokesAfterOneStokes) {
    auto image_path = WideSwizzledImage();
    const int file_id(0);

    // Returns the last profile of the last coordinate
    auto last_profile = [&](const std::vector<std::string>& coordinates) {
        std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
        carta::RegionHandler region_handler;
        int region_id(-1);
        EXPECT_TRUE(SetRegion(region_handler, file_id, region_id, {0, 0, 29, 0, 29, 9, 0, 9}, frame->CoordinateSystem(), false));
        std::vector<double> profile;
        for (auto& coordinate : coordinates) {
            CARTA::SetSpectralRequirements_SpectralConfig config;
            config.set_coordinate(coordinate);
            config.add_stats_types(CARTA::StatsType::Sum);
            EXPECT_TRUE(region_handler.SetSpectralRequirements(region_id, file_id, frame, {config}));
            float progress(0.0);
            EXPECT_TRUE(region_handler.FillSpectralProfileData(
                [&](CARTA::SpectralProfileData data) {
                    progress = data.progress();
                    profile = GetSpectralProfileValues<double>(data.profiles(0));
                },
                region_id, file_id, false));
            EXPECT_EQ(progress, 1.0);
        }
        return profile;
    };

    for (std::string computed : {"Ptotalz", "PFtotalz", "Plinearz", "PFlinearz", "Panglez"}) {
        auto expected = last_profile({computed});
        EXPECT_EQ(expected.size(), 5);
        for (std::string stokes : {"Qz", "Uz", "Vz"}) {
            EXPECT_EQ(last_profile({stokes, computed}), expected) << computed << " after " << stokes;
        }
    }
}

TEST_F(RegionSpectralProfileTest, Hdf5ProfileAfterFailedRead) {
    auto image_path = WideSwizzledImage();
    casacore::ArrayLattice<casacore::Bool> mask(casacore::Array<casacore::Bool>(casacore::IPosition(2, 30, 10), true));
    auto next_step = [&](Frame& frame, std::map<CARTA::StatsType, std::vector<double>>& results, float& progress) {
        return frame.GetLoaderSpectralData(1, AxisRange(0, 4), 0, mask, casacore::IPosition(2, 0, 0), results, progress, {});
    };
    auto complete = [&](Frame& frame) {
        std::map<CARTA::StatsType, std::vector<double>> results;
        float progress(0.0);
        while (progress < 1.0 && next_step(frame, results, progress)) {
        }
        EXPECT_EQ(progress, 1.0);
        return results;
    };
    std::map<CARTA::StatsType, std::vector<double>> expected;
    {
        // Closed before the file is damaged, because HDF5 shares its cached chunks with other readers of the file
        Frame good_frame(0, carta::FileLoader::GetLoader(image_path), "0");
        expected = complete(good_frame);
    }

    // Find column 15, which the loader reads in the second step
    haddr_t chunk_address;
    {
        H5::H5File file(image_path, H5F_ACC_RDONLY);
        auto dataset = file.openDataSet("0/SwizzledData/ZYXW");
        hsize_t chunk_offset[] = {0, 15, 0, 0};
        unsigned filter_mask;
        hsize_t chunk_bytes;
        ASSERT_GE(H5Dget_chunk_info_by_coord(dataset.getId(), chunk_offset, &filter_mask, &chunk_address, &chunk_bytes), 0);
    }
    auto swap_bytes = [&](std::string& bytes) {
        std::fstream file(image_path, std::ios::in | std::ios::out | std::ios::binary);
        std::string old_bytes(bytes.size(), 0);
        file.seekg(chunk_address);
        file.read(old_bytes.data(), old_bytes.size());
        file.seekp(chunk_address);
        file.write(bytes.data(), bytes.size());
        bytes = old_bytes;
        return file.good();
    };

    Frame frame(0, carta::FileLoader::GetLoader(image_path), "0");
    std::map<CARTA::StatsType, std::vector<double>> results;
    float progress(0.0);
    ASSERT_TRUE(next_step(frame, results, progress));
    ASSERT_LT(progress, 1.0);

    std::string bytes("damaged");
    ASSERT_TRUE(swap_bytes(bytes));
    ASSERT_FALSE(next_step(frame, results, progress));
    ASSERT_TRUE(swap_bytes(bytes)); // repair the file
    auto after_failure = complete(frame);
    EXPECT_EQ(after_failure[CARTA::StatsType::NumPixels], std::vector<double>(5, 300));
    EXPECT_EQ(after_failure, expected);
}

// Every profile must be of one of the two regions, not of the position of one and the mask of the other
TEST_F(RegionSpectralProfileTest, MoveHdf5RegionDuringProfile) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(Hdf5Images() / "noise_iquv.hdf5"), "0"));
    auto csys = frame->CoordinateSystem();
    const int file_id(0);
    const std::vector<std::vector<float>> regions = {{6, 6, 8, 6, 8, 8, 6, 8}, {1, 1, 5, 1, 5, 5, 1, 5}};

    CARTA::SetSpectralRequirements_SpectralConfig config;
    config.set_coordinate("z");
    config.add_stats_types(CARTA::StatsType::Sum);

    auto sum = [&](carta::RegionHandler& region_handler, int region_id) {
        double value(std::numeric_limits<double>::quiet_NaN());
        region_handler.FillSpectralProfileData(
            [&](CARTA::SpectralProfileData data) { value = GetSpectralProfileValues<double>(data.profiles(0))[0]; }, region_id, file_id,
            true);
        return value;
    };

    std::vector<double> expected;
    for (auto& points : regions) {
        carta::RegionHandler region_handler;
        int region_id(-1);
        ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, points, csys, false));
        ASSERT_TRUE(region_handler.SetSpectralRequirements(region_id, file_id, frame, {config}));
        expected.push_back(sum(region_handler, region_id));
    }

    carta::RegionHandler region_handler;
    int region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, regions[0], csys, false));
    ASSERT_TRUE(region_handler.SetSpectralRequirements(region_id, file_id, frame, {config}));
    auto region = region_handler.GetRegion(region_id);

    std::atomic<bool> stop(false);
    std::atomic<int> num_profiles(0), num_wrong(0);
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&]() {
            while (!stop) {
                double value = sum(region_handler, region_id);
                if (!std::isnan(value)) { // else cancelled
                    ++num_profiles;
                    num_wrong += (value != expected[0] && value != expected[1]);
                }
            }
        });
    }
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    for (int i = 1; std::chrono::steady_clock::now() < end; ++i) {
        SetRegion(region_handler, file_id, region_id, regions[i % 2], csys, false);
        region->GetLCRegion(file_id, csys, frame->ImageShape()); // cache it, as other requests do
    }
    stop = true;
    for (auto& thread : threads) {
        thread.join();
    }
    EXPECT_GT(num_profiles, 0);
    EXPECT_EQ(num_wrong, 0);
}

TEST_F(RegionSpectralProfileTest, ChangeCursorRequirementsDuringProfile) {
    Frame frame(0, carta::FileLoader::GetLoader(Hdf5Images() / "noise_iquv.hdf5"), "0");
    frame.SetCursor(3, 4);
    std::vector<CARTA::SetSpectralRequirements_SpectralConfig> configs(4);
    const std::vector<std::string> coordinates = {"Iz", "Qz", "Uz", "Vz"};
    for (int i = 0; i < 4; ++i) {
        configs[i].set_coordinate(coordinates[i]);
        configs[i].add_stats_types(CARTA::StatsType::Sum);
    }

    std::map<std::string, std::string> expected;
    ASSERT_TRUE(frame.SetSpectralRequirements(CURSOR_REGION_ID, configs));
    frame.FillSpectralProfileData(
        [&](CARTA::SpectralProfileData data) { expected[data.profiles(0).coordinate()] = data.profiles(0).raw_values_fp32(); },
        CURSOR_REGION_ID, false);
    ASSERT_EQ(expected.size(), configs.size());

    std::atomic<bool> stop(false);
    std::atomic<int> num_profiles(0), num_wrong(0);
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&]() {
            while (!stop) {
                frame.FillSpectralProfileData(
                    [&](CARTA::SpectralProfileData data) {
                        ++num_profiles;
                        num_wrong += (data.profiles(0).raw_values_fp32() != expected.at(data.profiles(0).coordinate()));
                    },
                    CURSOR_REGION_ID, false);
            }
        });
    }
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (std::chrono::steady_clock::now() < end) {
        frame.SetSpectralRequirements(CURSOR_REGION_ID, configs);
        frame.SetSpectralRequirements(CURSOR_REGION_ID, {});
    }
    stop = true;
    for (auto& thread : threads) {
        thread.join();
    }
    EXPECT_GT(num_profiles, 0);
    EXPECT_EQ(num_wrong, 0);
}

TEST_F(RegionSpectralProfileTest, SecondRequestGetsPartialProfilesWhileFirstRuns) {
    constexpr int width(10), depth(40), file_id(0);
    auto csys = casacore::CoordinateUtil::defaultCoords3D();
    auto image = std::make_shared<SlowImage>(casacore::IPosition(3, width, width, depth), csys);
    for (int z = 0; z < depth; ++z) {
        casacore::Array<float> channel(casacore::IPosition(3, width, width, 1), float(z));
        image->putSlice(channel, casacore::IPosition(3, 0, 0, z));
    }
    std::shared_ptr<Frame> frame(new Frame(file_id, carta::FileLoader::GetLoader(image, "slow_image"), "0"));

    carta::RegionHandler region_handler;
    int region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, {1, 1, 1, 8, 8, 8, 8, 1}, frame->CoordinateSystem(), false));
    auto message = SetSpectralRequirements(file_id, region_id, "z");
    ASSERT_TRUE(region_handler.SetSpectralRequirements(
        region_id, file_id, frame, {message.spectral_profiles().begin(), message.spectral_profiles().end()}));

    // Complete profile takes about 2 s; partial profiles are sent every second
    SlowImage::delay_ms = 50;

    // First request stops at its first partial profile, until the second request also has a partial profile
    std::promise<void> first_partial, second_partial;
    auto second_partial_future = second_partial.get_future();
    bool first_has_partial(false), second_in_time(false);
    CARTA::SpectralProfileData first_profile, second_profile;
    std::thread first_request([&]() {
        region_handler.FillSpectralProfileData(
            [&](CARTA::SpectralProfileData data) {
                if (!first_has_partial) {
                    first_has_partial = data.progress() < 1.0;
                    first_partial.set_value();
                    second_in_time = second_partial_future.wait_for(std::chrono::seconds(20)) == std::future_status::ready;
                }
                first_profile = data;
            },
            region_id, file_id, true);
    });
    EXPECT_EQ(first_partial.get_future().wait_for(std::chrono::seconds(20)), std::future_status::ready);

    bool second_has_partial(false);
    region_handler.FillSpectralProfileData(
        [&](CARTA::SpectralProfileData data) {
            if (!second_has_partial && (data.progress() < 1.0)) {
                second_has_partial = true;
                second_partial.set_value();
            }
            second_profile = data;
        },
        region_id, file_id, true);
    first_request.join();

    SlowImage::delay_ms = 0;

    ASSERT_TRUE(first_has_partial);
    ASSERT_TRUE(second_has_partial);
    ASSERT_TRUE(second_in_time);

    // Both requests, and the cache, have the complete profile
    CARTA::SpectralProfileData cached_profile;
    region_handler.FillSpectralProfileData([&](CARTA::SpectralProfileData data) { cached_profile = data; }, region_id, file_id, true);
    for (const auto& data : {first_profile, second_profile, cached_profile}) {
        ASSERT_EQ(data.progress(), 1.0);
        ASSERT_EQ(data.profiles(3).stats_type(), CARTA::StatsType::Mean);
        auto mean = GetSpectralProfileValues<double>(data.profiles(3));
        ASSERT_EQ(mean.size(), depth);
        for (int z = 0; z < depth; ++z) {
            ASSERT_DOUBLE_EQ(mean[z], z);
        }
    }
}

TEST_F(RegionSpectralProfileTest, ConcurrentHdf5RegionProfiles) {
    // The loader accumulates these profiles in several steps, in a map for all regions
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(Hdf5Images() / "1000x1000x2_nans.hdf5"), "0"));
    ASSERT_TRUE(frame->UseLoaderSpectralData(casacore::IPosition(2, 60, 60)));
    auto csys = frame->CoordinateSystem();
    constexpr int file_id(0), num_regions(2), num_threads(8);

    // Set requirements for two new regions, then return their ids
    auto set_regions = [&](carta::RegionHandler& region_handler) {
        std::vector<int> region_ids;
        for (float start : {100.0, 300.0}) {
            int region_id(-1);
            float end = start + 59;
            EXPECT_TRUE(SetRegion(region_handler, file_id, region_id, {start, start, start, end, end, end, end, start}, csys, false));
            auto message = SetSpectralRequirements(file_id, region_id, "z");
            EXPECT_TRUE(region_handler.SetSpectralRequirements(
                region_id, file_id, frame, {message.spectral_profiles().begin(), message.spectral_profiles().end()}));
            region_ids.push_back(region_id);
        }
        return region_ids;
    };
    auto get_profiles = [&](carta::RegionHandler& region_handler, int region_id) {
        std::string profiles;
        region_handler.FillSpectralProfileData(
            [&](CARTA::SpectralProfileData data) {
                data.set_region_id(0); // compare profiles of regions with different ids
                profiles = data.SerializeAsString();
            },
            region_id, file_id, true);
        return profiles;
    };

    // Expected profiles calculated by a single thread
    carta::RegionHandler region_handler;
    std::vector<std::string> expected;
    for (int region_id : set_regions(region_handler)) {
        expected.push_back(get_profiles(region_handler, region_id));
        ASSERT_FALSE(expected.back().empty());
    }
    ASSERT_NE(expected[0], expected[1]);

    // New region ids each time, so that the loader does not have their profiles
    for (int i = 0; i < 20; ++i) {
        auto region_ids = set_regions(region_handler);
        std::vector<std::string> results(num_threads);
        std::atomic<bool> start(false);
        std::vector<std::thread> threads;
        for (int t = 0; t < num_threads; ++t) {
            threads.emplace_back([&, t]() {
                while (!start) {
                    std::this_thread::yield();
                }
                results[t] = get_profiles(region_handler, region_ids[t % num_regions]);
            });
        }
        start = true;
        for (auto& thread : threads) {
            thread.join();
        }
        for (int t = 0; t < num_threads; ++t) {
            ASSERT_TRUE(results[t] == expected[t % num_regions]) << "thread " << t;
        }
    }
}
