/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

#include "CommonTestUtilities.h"
#include "Frame/Frame.h"
#include "ImageData/FileLoader.h"
#include "Region/Region.h"
#include "Region/RegionHandler.h"
#include "Util/Stokes.h"

using namespace carta;

class RegionHistogramTest : public ::testing::Test {
public:
    static CARTA::SetHistogramRequirements SetHistogramRequirements(int32_t file_id, int32_t region_id, const std::string& coordinate = "z",
        int32_t channel = CURRENT_Z, int32_t num_bins = AUTO_BIN_SIZE) {
        CARTA::SetHistogramRequirements set_histogram_requirements;
        set_histogram_requirements.set_file_id(file_id);
        set_histogram_requirements.set_region_id(region_id);
        auto* histograms = set_histogram_requirements.add_histograms();
        histograms->set_coordinate(coordinate);
        histograms->set_channel(channel);
        histograms->set_num_bins(num_bins);
        return set_histogram_requirements;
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
        }
        RegionState region_state(file_id, region_type, control_points, 0.0);
        return region_handler.SetRegion(region_id, region_state, csys);
    }

    static bool RegionHistogram(const std::string& image_path, const std::vector<float>& endpoints,
        CARTA::RegionHistogramData& region_histogram, const std::string& coordinate = "z", bool is_annotation = false) {
        auto loader = carta::FileLoader::GetLoader(image_path);
        std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
        carta::RegionHandler region_handler;

        // Set polygon region
        int file_id(0), region_id(-1);
        auto csys = frame->CoordinateSystem();
        if (!SetRegion(region_handler, file_id, region_id, endpoints, csys, is_annotation)) {
            return false;
        }

        // Set histogram requirements
        auto histogram_req_message = SetHistogramRequirements(file_id, region_id, coordinate);
        std::vector<CARTA::HistogramConfig> histogram_configs = {
            histogram_req_message.histograms().begin(), histogram_req_message.histograms().end()};
        if (!region_handler.SetHistogramRequirements(region_id, file_id, frame, histogram_configs)) {
            return false;
        }

        // Get histogram
        return region_handler.FillRegionHistogramData(
            [&](CARTA::RegionHistogramData histogram_data) { region_histogram = histogram_data; }, region_id, file_id);
    }

    static bool RegionHistogramMatched(const std::string& image_path0, const std::string& image_path1, const std::vector<float>& endpoints,
        CARTA::RegionHistogramData& region_histogram) {
        auto loader0 = carta::FileLoader::GetLoader(image_path0);
        std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
        auto loader1 = carta::FileLoader::GetLoader(image_path1);
        std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));
        carta::RegionHandler region_handler;

        // Set polygon region in image0
        int file_id(0), region_id(-1);
        auto csys = frame0->CoordinateSystem();
        if (!SetRegion(region_handler, file_id, region_id, endpoints, csys, false)) {
            return false;
        }
        // Set histogram requirements for region in image1
        file_id = 1;
        auto histogram_req_message = SetHistogramRequirements(file_id, region_id);
        std::vector<CARTA::HistogramConfig> histogram_configs = {
            histogram_req_message.histograms().begin(), histogram_req_message.histograms().end()};
        if (!region_handler.SetHistogramRequirements(region_id, file_id, frame1, histogram_configs)) {
            return false;
        }
        // Get histogram
        return region_handler.FillRegionHistogramData(
            [&](CARTA::RegionHistogramData histogram_data) { region_histogram = histogram_data; }, region_id, file_id);
    }
};

TEST_F(RegionHistogramTest, TestFitsRegionHistogram) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {1.0, 1.0, 1.0, 4.0, 4.0, 4.0, 4.0, 1.0};
    CARTA::RegionHistogramData histogram_data;
    bool ok = RegionHistogram(image_path, endpoints, histogram_data);

    // Check histogram data fields
    ASSERT_TRUE(ok);
    ASSERT_EQ(histogram_data.file_id(), 0);
    ASSERT_EQ(histogram_data.region_id(), 1);
    ASSERT_EQ(histogram_data.channel(), 0);
    ASSERT_EQ(histogram_data.stokes(), 0);
    ASSERT_TRUE(histogram_data.has_histograms());
    ASSERT_EQ(histogram_data.progress(), 1.0);
    ASSERT_TRUE(histogram_data.has_config());
    int expected_num_bins = sqrt(4 * 4); // region bounding box is 4x4
    ASSERT_EQ(histogram_data.histograms().num_bins(), expected_num_bins);

    FitsDataReader reader(image_path);
    auto image_data = reader.ReadRegion({1, 1, 0}, {5, 5, 1});
    double expected_mean = std::accumulate(image_data.begin(), image_data.end(), 0.0) / image_data.size();
    ASSERT_DOUBLE_EQ(histogram_data.histograms().mean(), expected_mean);
}

TEST_F(RegionHistogramTest, TestFitsAnnotationRegionHistogram) {
    auto image_path = FitsImages() / "noise_3d.fits";
    std::vector<float> endpoints = {0.0, 0.0, 0.0, 3.0, 3.0, 3.0, 3.0, 0.0};
    CARTA::RegionHistogramData histogram_data;
    bool ok = RegionHistogram(image_path, endpoints, histogram_data, "z", true);
    ASSERT_FALSE(ok);
}

TEST_F(RegionHistogramTest, TestStokesRegionHistogram) {
    auto image_path = FitsImages() / "noise_4d.fits"; // Stokes I and Q
    std::vector<float> endpoints = {1.0, 1.0, 1.0, 4.0, 4.0, 4.0, 4.0, 1.0};
    std::vector<std::string> coordinates{"z", "Iz", "Qz", "Uz", "Plinearz", "PFlinearz", "Panglez"};
    std::unordered_map<std::string, int> expected_stokes{{"z", 0}, {"Iz", 0}, {"Qz", 1}};
    int expected_num_bins = sqrt(4 * 4); // for 4x4 region

    for (auto& coordinate : coordinates) {
        CARTA::RegionHistogramData histogram_data;
        bool ok = RegionHistogram(image_path, endpoints, histogram_data, coordinate);

        if (expected_stokes.find(coordinate) != expected_stokes.end()) {
            ASSERT_TRUE(ok);
            ASSERT_TRUE(histogram_data.has_histograms());
            ASSERT_EQ(histogram_data.stokes(), expected_stokes[coordinate]);
            ASSERT_EQ(histogram_data.histograms().num_bins(), sqrt(4 * 4)); // for 4x4 region
            ASSERT_GT(histogram_data.histograms().bin_width(), 0.0);
            ASSERT_NE(histogram_data.histograms().first_bin_center(), 0.0);
            ASSERT_FALSE(std::isnan(histogram_data.histograms().mean()));
            ASSERT_FALSE(std::isnan(histogram_data.histograms().std_dev()));
        } else {
            // Histogram fails for U and all computed Stokes
            ASSERT_FALSE(ok);
            ASSERT_FALSE(histogram_data.has_histograms());
        }
    }
}

TEST_F(RegionHistogramTest, TestMatchedRegionHistogram) {
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    std::vector<float> endpoints = {1.0, 1.0, 1.0, 4.0, 4.0, 4.0, 4.0, 1.0};
    CARTA::RegionHistogramData histogram_data;
    bool ok = RegionHistogramMatched(image_path0, image_path1, endpoints, histogram_data);
    ASSERT_TRUE(ok);
    ASSERT_EQ(histogram_data.file_id(), 1);
    ASSERT_EQ(histogram_data.region_id(), 1);
    ASSERT_EQ(histogram_data.channel(), 0);
    ASSERT_EQ(histogram_data.stokes(), 0);
    ASSERT_TRUE(histogram_data.has_histograms());
    ASSERT_EQ(histogram_data.progress(), 1.0);
    ASSERT_TRUE(histogram_data.has_config());
    int expected_num_bins = sqrt(4 * 4); // region bounding box is 4x4
    ASSERT_EQ(histogram_data.histograms().num_bins(), expected_num_bins);
}

TEST_F(RegionHistogramTest, Issue1641ConcurrentSameCacheEntry) {
    auto image_path = FitsImages() / "500x500.fits";
    std::vector<float> points = {25.0, 25.0, 25.0, 475.0, 475.0, 475.0, 475.0, 25.0}; // large region for longer calculation

    // Reference result calculated by a single thread
    CARTA::RegionHistogramData reference;
    ASSERT_TRUE(RegionHistogram(image_path, points, reference));

    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, points, frame->CoordinateSystem(), false));
    auto histogram_req_message = SetHistogramRequirements(file_id, region_id);
    std::vector<CARTA::HistogramConfig> histogram_configs = {
        histogram_req_message.histograms().begin(), histogram_req_message.histograms().end()};
    ASSERT_TRUE(region_handler.SetHistogramRequirements(region_id, file_id, frame, histogram_configs));

    constexpr int num_threads = 8;
    std::vector<CARTA::RegionHistogramData> results(num_threads);
    std::vector<int> succeeded(num_threads, 0);
    std::atomic<bool> start(false);
    std::vector<std::thread> threads;
    for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back([&, i]() {
            while (!start.load()) {
                std::this_thread::yield();
            }
            succeeded[i] = region_handler.FillRegionHistogramData(
                [&](CARTA::RegionHistogramData histogram_data) { results[i] = histogram_data; }, region_id, file_id);
        });
    }
    start = true;
    for (auto& thread : threads) {
        thread.join();
    }

    // All threads share one cache entry, so results must be identical.
    for (int i = 0; i < num_threads; ++i) {
        ASSERT_TRUE(succeeded[i]);
        ASSERT_TRUE(results[i].has_histograms());
        ASSERT_EQ(results[i].SerializeAsString(), results[0].SerializeAsString());
    }

    // Compare with the separately calculated reference. Mean and standard deviation use a parallel (OpenMP) sum,
    // so they can differ from an independent calculation in the last bits.
    const auto& histogram = results[0].histograms();
    const auto& expected = reference.histograms();
    ASSERT_EQ(histogram.num_bins(), expected.num_bins());
    ASSERT_DOUBLE_EQ(histogram.bin_width(), expected.bin_width());
    ASSERT_DOUBLE_EQ(histogram.first_bin_center(), expected.first_bin_center());
    ASSERT_EQ(histogram.bins_size(), expected.bins_size());
    for (int i = 0; i < histogram.bins_size(); ++i) {
        ASSERT_EQ(histogram.bins(i), expected.bins(i));
    }
    ASSERT_NEAR(histogram.mean(), expected.mean(), 1e-9 * std::max(1.0, std::abs(expected.mean())));
    ASSERT_NEAR(histogram.std_dev(), expected.std_dev(), 1e-9 * std::max(1.0, std::abs(expected.std_dev())));
}

TEST_F(RegionHistogramTest, OldRegionResultNotCachedAfterClear) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    int file_id(0), region_id(1);
    auto requirements = SetHistogramRequirements(file_id, region_id, "z", CURRENT_Z, 2);
    carta::RegionHistogram region_histogram(region_id, file_id, {requirements.histograms(0)});
    std::vector<HistogramConfig> configs;
    ASSERT_TRUE(region_histogram.GetConfigurations(file_id, configs));
    auto config = configs[0];

    // Old region is 2x2 pixels, new region is 4x4 pixels
    StokesSource stokes_source(0, AxisRange(0));
    auto shape = frame->ImageShape();
    casacore::IPosition blc(shape.size(), 0), old_trc(shape.size(), 0), new_trc(shape.size(), 0);
    old_trc(0) = old_trc(1) = 1;
    new_trc(0) = new_trc(1) = 3;
    StokesRegion old_region(stokes_source, casacore::ImageRegion(casacore::LCBox(blc, old_trc, shape)));
    StokesRegion new_region(stokes_source, casacore::ImageRegion(casacore::LCBox(blc, new_trc, shape)));

    // Region changes (cache cleared) after old region request gets its cache entry, but before it stores the result
    auto old_cache = region_histogram.GetCacheEntry(file_id, stokes_source);
    region_histogram.ClearCache();
    CARTA::RegionHistogramData data;
    ASSERT_TRUE(region_histogram.GetRegionHistogramData(file_id, frame, config, old_region, old_cache, data));
    ASSERT_EQ(std::accumulate(data.histograms().bins().begin(), data.histograms().bins().end(), 0), 4);

    // Next request must not use the old region result
    auto new_cache = region_histogram.GetCacheEntry(file_id, stokes_source);
    ASSERT_TRUE(region_histogram.GetRegionHistogramData(file_id, frame, config, new_region, new_cache, data));
    ASSERT_EQ(std::accumulate(data.histograms().bins().begin(), data.histograms().bins().end(), 0), 16);
}

TEST_F(RegionHistogramTest, ClosedFileResultNotCached) {
    const std::vector<float> points = {1, 1, 1, 4, 4, 4, 4, 1};
    auto old_path = FitsImages() / "noise_3d.fits";
    auto new_path = FitsImages() / "noise_10px_10px.fits";
    CARTA::RegionHistogramData old_expected, new_expected;
    ASSERT_TRUE(RegionHistogram(old_path, points, old_expected));
    ASSERT_TRUE(RegionHistogram(new_path, points, new_expected));
    ASSERT_NE(old_expected.histograms().mean(), new_expected.histograms().mean());

    std::shared_ptr<Frame> old_frame(new Frame(0, carta::FileLoader::GetLoader(old_path), "0"));
    std::shared_ptr<Frame> new_frame(new Frame(0, carta::FileLoader::GetLoader(new_path), "0"));
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, points, old_frame->CoordinateSystem(), false));
    auto config = SetHistogramRequirements(file_id, region_id).histograms(0);

    // Close the file between the results of two configs, as when it is closed while a worker calculates histograms
    ASSERT_TRUE(region_handler.SetHistogramRequirements(region_id, file_id, old_frame, {config, config}));
    int num_results(0);
    region_handler.FillRegionHistogramData(
        [&](CARTA::RegionHistogramData data) {
            if (++num_results == 1) {
                old_frame->WaitForTaskCancellation();
                region_handler.RemoveFrame(file_id);
            }
        },
        region_id, file_id);
    EXPECT_EQ(num_results, 1);

    // Another file with the same id must not use the histogram of the closed file
    ASSERT_TRUE(region_handler.SetHistogramRequirements(region_id, file_id, new_frame, {config}));
    CARTA::RegionHistogramData data;
    ASSERT_TRUE(region_handler.FillRegionHistogramData(
        [&](CARTA::RegionHistogramData histogram_data) { data = histogram_data; }, region_id, file_id));
    EXPECT_EQ(data.histograms().mean(), new_expected.histograms().mean());
}

TEST_F(RegionHistogramTest, MissingChannelIsSkipped) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    int file_id(0), last_channel(frame->Depth() - 1);
    std::vector<CARTA::HistogramConfig> configs;
    for (int channel : {last_channel + 1, 1000000, -3, last_channel}) {
        configs.push_back(SetHistogramRequirements(file_id, IMAGE_REGION_ID, "z", channel).histograms(0));
    }

    for (int region_id : {IMAGE_REGION_ID, CUBE_REGION_ID}) {
        ASSERT_TRUE(frame->SetHistogramRequirements(region_id, configs));
    }
    std::vector<int> channels;
    auto callback = [&](CARTA::RegionHistogramData data) { channels.push_back(data.channel()); };
    EXPECT_TRUE(frame->FillRegionHistogramData(callback, IMAGE_REGION_ID, file_id, false));
    EXPECT_EQ(channels, std::vector<int>({last_channel}));
    // The cube histogram is calculated by the session
    EXPECT_FALSE(frame->FillRegionHistogramData(callback, CUBE_REGION_ID, file_id, false));
}
