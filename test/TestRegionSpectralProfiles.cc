/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/images/Images/TempImage.h>
#include <chrono>
#include <cmath>
#include <functional>
#include <thread>

#include "CommonTestUtilities.h"
#include "ExpectedStatistics.h"
#include "ImageData/FileLoader.h"
#include "ImageData/Hdf5Loader.h"
#include "ReadHookImage.h"
#include "Region/Region.h"
#include "Region/RegionHandler.h"
#include "src/Frame/Frame.h"

using namespace carta;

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
            const casacore::IPosition& origin, std::mutex& mutex, std::map<CARTA::StatsType, std::vector<double>>& results,
            float& progress) override {
            used = true;
            return Hdf5Loader::GetRegionSpectralData(id, range, stokes, mask, origin, mutex, results, progress);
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
        // The tests use 4 x 4 boxes. Only the HDF5 image reads their profiles through the loader.
        ASSERT_EQ(_frame->UseLoaderSpectralData(casacore::IPosition(2, 4, 4)), GetParam() == "hdf5");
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

// The FITS image goes through casacore. The HDF5 image goes through the loader, because it has swizzled data.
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

INSTANTIATE_TEST_SUITE_P(RegionSpectralProfileTest, ComputedStokesSpectralProfileTest, ::testing::Values("fits", "hdf5"),
    [](const ::testing::TestParamInfo<std::string>& info) { return info.param; });

// The same 4 x 4 box of the same image, in FITS and in HDF5, with the unit and beam of the test parameter.
// The FITS image goes through casacore. The HDF5 image goes through the loader, because it has swizzled data.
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

    // Only the HDF5 image reads the profile of a 4 x 4 box through the loader
    auto hdf5_frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(hdf5_path), "0");
    ASSERT_TRUE(hdf5_frame->UseLoaderSpectralData(casacore::IPosition(2, 4, 4)));
    auto fits_frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(fits_path), "0");
    ASSERT_FALSE(fits_frame->UseLoaderSpectralData(casacore::IPosition(2, 4, 4)));

    auto fits_profiles = Profiles(fits_path);
    auto hdf5_profiles = Profiles(hdf5_path);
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
        if (has_flux) {
            // Each format against the expected conversion, and against each other
            ExpectRelativelyNear(fits_flux[z], fits_sum[z] * flux_per_sum, 1e-6, channel + ", FITS");
            ExpectRelativelyNear(hdf5_flux[z], hdf5_sum[z] * flux_per_sum, 1e-6, channel + ", HDF5");
            ExpectRelativelyNear(hdf5_flux[z], fits_flux[z], 1e-6, channel);
        } else {
            EXPECT_TRUE(std::isnan(fits_flux[z])) << channel;
            EXPECT_TRUE(std::isnan(hdf5_flux[z])) << channel << ", value " << hdf5_flux[z];
        }
    }
}

INSTANTIATE_TEST_SUITE_P(
    RegionSpectralProfileTest, FluxDensitySpectralProfileTest, ::testing::ValuesIn(FluxDensityCases()), FluxDensityCaseName);
