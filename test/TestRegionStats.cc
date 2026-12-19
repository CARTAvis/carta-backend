/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Region/Region.h"
#include "Region/RegionHandler.h"
#include "src/Frame/Frame.h"

using namespace carta;

class RegionStatsTest : public ::testing::Test {
public:
    static CARTA::SetStatsRequirements SetStatsRequirements(int32_t file_id, int32_t region_id) {
        CARTA::SetStatsRequirements set_stats_requirements;
        set_stats_requirements.set_file_id(file_id);
        set_stats_requirements.set_region_id(region_id);
        auto* stats_config = set_stats_requirements.add_stats_configs();
        stats_config->add_stats_types(CARTA::StatsType::NumPixels);
        stats_config->add_stats_types(CARTA::StatsType::Sum);
        stats_config->add_stats_types(CARTA::StatsType::Mean);
        stats_config->add_stats_types(CARTA::StatsType::RMS);
        stats_config->add_stats_types(CARTA::StatsType::Sigma);
        stats_config->add_stats_types(CARTA::StatsType::SumSq);
        stats_config->add_stats_types(CARTA::StatsType::Min);
        stats_config->add_stats_types(CARTA::StatsType::Max);
        return set_stats_requirements;
    }

    static bool SetRegion(carta::RegionHandler& region_handler, int file_id, int& region_id, const std::vector<float>& points,
        std::shared_ptr<casacore::CoordinateSystem> csys, bool is_annotation) {
        std::vector<CARTA::Point> control_points;
        for (auto i = 0; i < points.size(); i += 2) {
            control_points.push_back(Message::Point(points[i], points[i + 1]));
        }

        // Define RegionState for line region and set region (region_id updated)
        auto npoints(control_points.size());
        CARTA::RegionType region_type = CARTA::RegionType::POLYGON;
        if (is_annotation) {
            region_type = CARTA::RegionType::ANNPOLYGON;
        } else if (npoints == 3) {
            region_type = CARTA::RegionType::ANNULUS;
        }
        RegionState region_state(file_id, region_type, control_points, 0.0);
        return region_handler.SetRegion(region_id, region_state, csys);
    }

    static bool RegionStats(const std::string& image_path, const std::vector<float>& endpoints, CARTA::RegionStatsData& region_stats,
        bool is_annotation = false) {
        auto loader = carta::FileLoader::GetLoader(image_path);
        std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
        carta::RegionHandler region_handler;

        // Set polygon region
        int file_id(0), region_id(-1);
        auto csys = frame->CoordinateSystem();
        if (!SetRegion(region_handler, file_id, region_id, endpoints, csys, is_annotation)) {
            return false;
        }

        // Set stats requirements
        auto stats_req_message = SetStatsRequirements(file_id, region_id);
        std::vector<CARTA::SetStatsRequirements_StatsConfig> stats_configs = {
            stats_req_message.stats_configs().begin(), stats_req_message.stats_configs().end()};
        if (!region_handler.SetStatsRequirements(region_id, file_id, frame, stats_configs)) {
            return false;
        }

        // Get stats
        return region_handler.FillRegionStatsData(
            [&](CARTA::RegionStatsData stats_data) { region_stats = stats_data; }, region_id, file_id);
    }
};

TEST_F(RegionStatsTest, TestFitsRegionStats) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {1.0, 1.0, 1.0, 4.0, 4.0, 4.0, 4.0, 1.0};
    CARTA::RegionStatsData stats_data;
    bool ok = RegionStats(image_path, endpoints, stats_data);

    // Check stats fields
    ASSERT_TRUE(ok);
    ASSERT_EQ(stats_data.file_id(), 0);
    ASSERT_EQ(stats_data.region_id(), 1);
    ASSERT_EQ(stats_data.channel(), 0);
    ASSERT_EQ(stats_data.stokes(), 0);
    ASSERT_GT(stats_data.statistics_size(), 0);

    // Calc expected stats from image data
    FitsDataReader reader(image_path);
    auto image_data = reader.ReadRegion({1, 1, 0}, {5, 5, 1});
    double expected_sum = std::accumulate(image_data.begin(), image_data.end(), 0.0);
    double expected_mean = expected_sum / image_data.size();
    double expected_min = *std::min_element(image_data.begin(), image_data.end());
    double expected_max = *std::max_element(image_data.begin(), image_data.end());

    // Check some stats
    for (size_t i = 0; i < stats_data.statistics_size(); ++i) {
        if (stats_data.statistics(i).stats_type() == CARTA::StatsType::NumPixels) {
            ASSERT_DOUBLE_EQ(stats_data.statistics(i).value(), (double)image_data.size());
        } else if (stats_data.statistics(i).stats_type() == CARTA::StatsType::Sum) {
            ASSERT_DOUBLE_EQ(stats_data.statistics(i).value(), expected_sum);
        } else if (stats_data.statistics(i).stats_type() == CARTA::StatsType::Mean) {
            ASSERT_DOUBLE_EQ(stats_data.statistics(i).value(), expected_mean);
        } else if (stats_data.statistics(i).stats_type() == CARTA::StatsType::Min) {
            ASSERT_DOUBLE_EQ(stats_data.statistics(i).value(), expected_min);
        } else if (stats_data.statistics(i).stats_type() == CARTA::StatsType::Max) {
            ASSERT_DOUBLE_EQ(stats_data.statistics(i).value(), expected_max);
        }
    }
}

TEST_F(RegionStatsTest, TestFitsAnnotationRegionStats) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {0.0, 0.0, 0.0, 3.0, 3.0, 3.0, 3.0, 0.0};
    CARTA::RegionStatsData stats_data;
    bool ok = RegionStats(image_path, endpoints, stats_data, true);
    ASSERT_FALSE(ok);
}

// Image statistics of the same image, in FITS and in HDF5, with the unit and beam of the test parameter.
// The FITS image goes through casacore. The HDF5 image uses the statistics stored in the file.
class FluxDensityImageStatsTest : public ::testing::TestWithParam<FluxDensityCase> {
public:
    // Returns the FluxDensity and Sum image statistics of each channel of stokes I
    static std::vector<std::map<CARTA::StatsType, double>> ImageStats(const fs::path& image_path, bool uses_loader_stats) {
        std::shared_ptr<carta::FileLoader> loader = carta::FileLoader::GetLoader(image_path);
        auto frame = std::make_shared<Frame>(0, loader, "0");
        EXPECT_EQ(loader->GetImageStats(0, 0).full, uses_loader_stats);

        CARTA::SetStatsRequirements_StatsConfig config;
        config.set_coordinate("z");
        config.add_stats_types(CARTA::StatsType::Sum);
        config.add_stats_types(CARTA::StatsType::FluxDensity);
        EXPECT_TRUE(frame->SetStatsRequirements(IMAGE_REGION_ID, {config}));

        std::vector<std::map<CARTA::StatsType, double>> channel_stats;
        for (int z = 0; z < frame->Depth(); ++z) {
            std::string message;
            if (z > 0) {
                EXPECT_TRUE(frame->SetImageChannels(z, 0, message)) << message;
            }
            std::map<CARTA::StatsType, double> stats;
            EXPECT_TRUE(frame->FillRegionStatsData(
                [&](CARTA::RegionStatsData stats_data) {
                    for (const auto& statistic : stats_data.statistics()) {
                        stats[statistic.stats_type()] = statistic.value();
                    }
                },
                IMAGE_REGION_ID, 0));
            channel_stats.push_back(stats);
        }
        return channel_stats;
    }
};

TEST_P(FluxDensityImageStatsTest, HDF5MatchesFITS) {
    auto [unit, has_beam, flux_per_sum] = GetParam();
    bool has_flux = std::isfinite(flux_per_sum);
    auto fits_stats = ImageStats(CopyImageWithUnit(FitsImages() / "noise_iquv.fits", unit, has_beam), false);
    auto hdf5_stats = ImageStats(CopyImageWithUnit(Hdf5Images() / "noise_iquv.hdf5", unit, has_beam), true);
    ASSERT_EQ(fits_stats.size(), 5);
    ASSERT_EQ(hdf5_stats.size(), fits_stats.size());

    for (size_t z = 0; z < fits_stats.size(); ++z) {
        auto channel = fmt::format("channel {}", z);
        for (auto stats_type : {CARTA::StatsType::Sum, CARTA::StatsType::FluxDensity}) {
            ASSERT_TRUE(fits_stats[z].count(stats_type)) << channel << ", FITS " << stats_type;
            ASSERT_TRUE(hdf5_stats[z].count(stats_type)) << channel << ", HDF5 " << stats_type;
        }
        double fits_sum = fits_stats[z].at(CARTA::StatsType::Sum);
        double fits_flux = fits_stats[z].at(CARTA::StatsType::FluxDensity);
        double hdf5_flux = hdf5_stats[z].at(CARTA::StatsType::FluxDensity);
        // The HDF5 file stores the sum in single precision
        ExpectRelativelyNear(hdf5_stats[z].at(CARTA::StatsType::Sum), fits_sum, 1e-5, channel);
        if (has_flux) {
            // Each format against the expected conversion, and against each other
            ExpectRelativelyNear(fits_flux, fits_sum * flux_per_sum, 1e-6, channel + ", FITS");
            ExpectRelativelyNear(hdf5_flux, hdf5_stats[z].at(CARTA::StatsType::Sum) * flux_per_sum, 1e-6, channel + ", HDF5");
            ExpectRelativelyNear(hdf5_flux, fits_flux, 1e-5, channel);
        } else {
            EXPECT_TRUE(std::isnan(fits_flux)) << channel;
            EXPECT_TRUE(std::isnan(hdf5_flux)) << channel << ", value " << hdf5_flux;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(RegionStatsTest, FluxDensityImageStatsTest, ::testing::ValuesIn(FluxDensityCases()), FluxDensityCaseName);

TEST_F(RegionStatsTest, TestFitsAnnulusRegionStats) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {2.5, 2.5, 2.0, 2.0, 1.0, 1.0};
    CARTA::RegionStatsData stats_data;
    bool ok = RegionStats(image_path, endpoints, stats_data);

    // Check stats fields
    ASSERT_TRUE(ok);
    ASSERT_EQ(stats_data.file_id(), 0);
    ASSERT_EQ(stats_data.region_id(), 1);
    ASSERT_EQ(stats_data.channel(), 0);
    ASSERT_EQ(stats_data.stokes(), 0);
    ASSERT_GT(stats_data.statistics_size(), 0);

    FitsDataReader reader(image_path);
    auto data = reader.ReadRegion({1, 1, 0}, {5, 5, 1});
    double expected_sum = 0;
    for (int index : {1, 2, 4, 7, 8, 11, 13, 14})
        expected_sum += data[index];
    for (const auto& statistic : stats_data.statistics()) {
        if (statistic.stats_type() == CARTA::StatsType::NumPixels) {
            EXPECT_DOUBLE_EQ(statistic.value(), 8);
        } else if (statistic.stats_type() == CARTA::StatsType::Sum) {
            EXPECT_NEAR(statistic.value(), expected_sum, 1e-6);
        } else if (statistic.stats_type() == CARTA::StatsType::Mean) {
            EXPECT_NEAR(statistic.value(), expected_sum / 8, 1e-6);
        }
    }
}
