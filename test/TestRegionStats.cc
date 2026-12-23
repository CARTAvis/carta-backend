/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/images/Images/TempImage.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <future>
#include <thread>

#include "CommonTestUtilities.h"
#include "ExpectedStatistics.h"
#include "ImageData/FileLoader.h"
#include "ImageStats/StatsCalculator.h"
#include "ReadHookImage.h"
#include "Region/Region.h"
#include "Region/RegionAnalysis/RegionStatistics.h"
#include "Region/RegionHandler.h"
#include "Session/Session.h"
#include "src/Frame/Frame.h"

using namespace carta;

class StatsCacheFrame : public Frame {
public:
    using Frame::_image_stats;
    using Frame::Frame;
};

class StatsQueueSession : public Session {
public:
    StatsQueueSession(std::shared_ptr<Frame> frame) : Session(nullptr, nullptr, 0, "", nullptr) {
        _frames[0] = frame;
    }
    ~StatsQueueSession() {
        WaitForStatsTask();
    }

    // Queue messages as they would arrive while the stats task is busy, so that one task finds them all.
    void QueueWhileBusy(const std::vector<CARTA::SetStatsRequirements>& messages) {
        std::lock_guard<std::mutex> guard(_stats_queue_mutex);
        _queued_stats_requirements.insert(_queued_stats_requirements.end(), messages.begin(), messages.end());
        ScheduleStatsTask();
    }

    bool WaitForStatsTask() {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (std::chrono::steady_clock::now() < deadline) {
            {
                std::lock_guard<std::mutex> guard(_stats_queue_mutex);
                // The task holds a reference to the session until it is deleted.
                if (!_is_stats_task_queued && GetRefCount() == 0) {
                    return true;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }

    using Session::_out_msgs;
    using Session::DeleteFrame;
    using Session::QueueRegionStatsData;
};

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
        stats_config->add_stats_types(CARTA::StatsType::Median);
        stats_config->add_stats_types(CARTA::StatsType::MedAbsDevMed);
        stats_config->add_stats_types(CARTA::StatsType::Quartile);
        stats_config->add_stats_types(CARTA::StatsType::Q1);
        stats_config->add_stats_types(CARTA::StatsType::Q3);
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
        }
        RegionState region_state(file_id, region_type, control_points, 0.0);
        return region_handler.SetRegion(region_id, region_state, csys);
    }

    static void CheckRobustStatistics(const CARTA::RegionStatsData& data, const std::vector<float>& pixels) {
        auto expected = ExpectedStatistics(pixels);
        for (const auto& stat : data.statistics()) {
            auto it = expected.find(stat.stats_type());
            if (it != expected.end()) {
                EXPECT_NEAR(stat.value(), it->second, 1e-7) << CARTA::StatsType_Name(stat.stats_type());
                expected.erase(it);
            }
        }
        EXPECT_TRUE(expected.empty());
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
    CheckRobustStatistics(stats_data, image_data);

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

TEST_F(RegionStatsTest, TestRegionStatisticsAfterBasicRequest) {
    auto path = FitsImages() / "noise_3d.fits";
    auto frame = std::make_shared<Frame>(0, FileLoader::GetLoader(path), "0");
    carta::RegionHandler handler;
    int region_id(-1);
    ASSERT_TRUE(SetRegion(handler, 0, region_id, {1, 1, 1, 4, 4, 4, 4, 1}, frame->CoordinateSystem(), false));
    CARTA::RegionStatsData data;
    auto receive = [&](CARTA::RegionStatsData response) { data = response; };
    CARTA::SetStatsRequirements_StatsConfig basic;
    basic.add_stats_types(CARTA::StatsType::Mean);
    ASSERT_TRUE(handler.SetStatsRequirements(region_id, 0, frame, {basic}));
    ASSERT_TRUE(handler.FillRegionStatsData(receive, region_id, 0));
    ASSERT_EQ(data.statistics_size(), 1);
    const double mean = data.statistics(0).value();

    auto request = SetStatsRequirements(0, region_id);
    ASSERT_TRUE(handler.SetStatsRequirements(region_id, 0, frame, {request.stats_configs(0)}));
    ASSERT_TRUE(handler.FillRegionStatsData(receive, region_id, 0));
    ASSERT_EQ(data.statistics_size(), request.stats_configs(0).stats_types_size());
    ASSERT_EQ(data.statistics(2).stats_type(), CARTA::StatsType::Mean);
    EXPECT_DOUBLE_EQ(data.statistics(2).value(), mean);
    CheckRobustStatistics(data, FitsDataReader(path).ReadRegion({1, 1, 0}, {5, 5, 1}));
}

TEST_F(RegionStatsTest, TestRapidStatisticsRequestsCalculateOnlyLatestRequirements) {
    // Selecting five statistics one by one sends five requirement messages. Those that wait for the stats task are applied in order,
    // and the image statistics are calculated once, for the latest requirements.
    auto path = FitsImages() / "noise_3d.fits";
    auto frame = std::make_shared<StatsCacheFrame>(0, FileLoader::GetLoader(path), "0");
    StatsQueueSession session(frame);
    CARTA::SetStatsRequirements request;
    request.set_file_id(0);
    request.set_region_id(IMAGE_REGION_ID);
    auto config = request.add_stats_configs();
    std::vector<CARTA::SetStatsRequirements> messages;
    for (auto type : {CARTA::StatsType::Median, CARTA::StatsType::Q1, CARTA::StatsType::Q3, CARTA::StatsType::Quartile,
             CARTA::StatsType::MedAbsDevMed}) {
        config->add_stats_types(type);
        messages.push_back(request);
    }
    session.QueueWhileBusy(messages);
    ASSERT_TRUE(session.WaitForStatsTask());

    ASSERT_EQ(session._out_msgs.size(), 1);
    std::pair<std::vector<char>, bool> encoded;
    ASSERT_TRUE(session._out_msgs.try_pop(encoded));
    const auto& bytes = encoded.first;
    auto response = Message::DecodeMessage<CARTA::RegionStatsData>(std::string_view(bytes.data(), bytes.size()));
    ASSERT_EQ(response.statistics_size(), 5);
    auto expected = ExpectedStatistics(FitsDataReader(path).ReadRegion({0, 0, 0}, {frame->Width(), frame->Height(), 1}));
    for (int i = 0; i < response.statistics_size(); ++i) {
        EXPECT_EQ(response.statistics(i).stats_type(), config->stats_types(i));
        EXPECT_NEAR(response.statistics(i).value(), expected.at(response.statistics(i).stats_type()), 1e-7);
    }
    ASSERT_EQ(frame->_image_stats.size(), 1);
    EXPECT_EQ(frame->_image_stats.begin()->second.size(), 5);
}

// Image that advises reading it in tiles, as a FITS or HDF5 image does, instead of all at once as an image in memory does.
// Its iterators read through doGetSlice, as for those images, instead of referring to the pixels in memory.
class TiledReadHookImage : public ReadHookImage {
public:
    TiledReadHookImage(const casacore::IPosition& shape, const casacore::IPosition& tile) : ReadHookImage(shape), _tile(tile) {}

    casacore::ImageInterface<float>* cloneII() const override {
        return new TiledReadHookImage(*this);
    }
    casacore::uInt advisedMaxPixels() const override {
        return _tile.product();
    }

protected:
    casacore::IPosition doNiceCursorShape(casacore::uInt) const override {
        return _tile;
    }
    casacore::LatticeIterInterface<float>* makeIter(const casacore::LatticeNavigator& navigator, casacore::Bool use_ref) const override {
        return casacore::Lattice<float>::makeIter(navigator, use_ref);
    }

private:
    casacore::IPosition _tile;
};

// Session with a file of 1000x1000 pixels whose first pixel read after Start() blocks for 100 ms, and tells the test when it starts.
class CloseDuringStatsTest : public RegionStatsTest {
public:
    void SetUp() override {
        _image = std::make_shared<ReadHookImage>(casacore::IPosition(3, 1000, 1000, 1));
        casacore::Array<float> pixels(_image->shape());
        indgen(pixels);
        _image->put(pixels);
        _session = std::make_unique<StatsQueueSession>(std::make_shared<Frame>(0, FileLoader::GetLoader(_image, "read-hook-test"), "0"));
    }

    // Call before the calculation is queued; returns once it is reading pixels.
    void Start() {
        _image->SetReadHook([this](const casacore::Slicer&) {
            if (!_reading.exchange(true)) {
                _reading_promise.set_value();
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        });
    }
    void WaitUntilReading() {
        ASSERT_EQ(_reading_promise.get_future().wait_for(std::chrono::seconds(30)), std::future_status::ready);
    }

    // Closing or removing waited for the calculation: nothing is sent after it returns.
    void ExpectNothingSentAfter(const std::function<void()>& close) {
        close();
        const auto sent_at_close = _session->_out_msgs.size();
        ASSERT_TRUE(_session->WaitForStatsTask());
        EXPECT_EQ(_session->_out_msgs.size(), sent_at_close);
    }

    int SetRegion() {
        CARTA::SetRegion set_region;
        set_region.set_file_id(0);
        set_region.set_region_id(-1);
        auto region_info = set_region.mutable_region_info();
        region_info->set_region_type(CARTA::RegionType::RECTANGLE);
        *region_info->add_control_points() = Message::Point(500, 500);
        *region_info->add_control_points() = Message::Point(900, 900);
        EXPECT_TRUE(_session->OnSetRegion(set_region, 0, true));
        return 1;
    }

    CARTA::SetStatsRequirements MedianRequirements(int region_id) {
        CARTA::SetStatsRequirements request;
        request.set_file_id(0);
        request.set_region_id(region_id);
        auto config = request.add_stats_configs();
        config->set_coordinate("z");
        config->add_stats_types(CARTA::StatsType::Median);
        return request;
    }

protected:
    std::shared_ptr<ReadHookImage> _image;
    std::unique_ptr<StatsQueueSession> _session;
    std::atomic<bool> _reading = false;
    std::promise<void> _reading_promise;
};

TEST_F(CloseDuringStatsTest, CloseFileDuringImageStatistics) {
    // The stats task calculates image statistics outside _frame_mutex; closing the file waits for them.
    Start();
    _session->QueueStatsRequirements(MedianRequirements(IMAGE_REGION_ID));
    WaitUntilReading();
    ExpectNothingSentAfter([&] { _session->DeleteFrame(0); });
}

TEST_F(CloseDuringStatsTest, CloseAllFilesDuringRegionStatistics) {
    int region_id = SetRegion();
    Start();
    _session->QueueStatsRequirements(MedianRequirements(region_id));
    WaitUntilReading();
    ExpectNothingSentAfter([&] { _session->DeleteFrame(ALL_FILES); });
}

TEST_F(CloseDuringStatsTest, RemoveRegionDuringRegionStatistics) {
    int region_id = SetRegion();
    Start();
    _session->QueueStatsRequirements(MedianRequirements(region_id));
    WaitUntilReading();
    CARTA::RemoveRegion remove_region;
    remove_region.set_region_id(region_id);
    ExpectNothingSentAfter([&] { _session->OnRemoveRegion(remove_region); });
}

// Closes the file or removes the region while statistics read an image in 100 tiles, 10 ms each. Without a cancellation, the main
// thread waits until the calculation has read them all.
struct CancelStatsCase {
    std::string name;
    int region_id;
    CARTA::StatsType stats_type; // calculated by casacore::ImageStatistics (Sum), or in several passes (Median)
    std::function<void(StatsQueueSession&)> cancel;
};

class CancelStatsTest : public ::testing::TestWithParam<CancelStatsCase> {};

TEST_P(CancelStatsTest, StopsReadingPixels) {
    const casacore::IPosition shape(3, 2500, 2500, 1), tile(3, 250, 250, 1);
    const int num_tiles = 100;
    auto image = std::make_shared<TiledReadHookImage>(shape, tile);
    casacore::Array<float> pixels(shape);
    indgen(pixels);
    image->put(pixels);
    StatsQueueSession session(std::make_shared<Frame>(0, FileLoader::GetLoader(image, "read-hook-test"), "0"));
    if (GetParam().region_id > 0) {
        CARTA::SetRegion set_region;
        set_region.set_file_id(0);
        set_region.set_region_id(-1);
        auto region_info = set_region.mutable_region_info();
        region_info->set_region_type(CARTA::RegionType::RECTANGLE);
        *region_info->add_control_points() = Message::Point(1250, 1250);
        *region_info->add_control_points() = Message::Point(2490, 2490);
        ASSERT_TRUE(session.OnSetRegion(set_region, 0, true));
    }

    std::atomic<int> reads(0);
    std::promise<void> reading;
    image->SetReadHook([&](const casacore::Slicer&) {
        if (++reads == 3) {
            reading.set_value();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    });
    CARTA::SetStatsRequirements request;
    request.set_file_id(0);
    request.set_region_id(GetParam().region_id);
    auto config = request.add_stats_configs();
    config->set_coordinate("z");
    config->add_stats_types(GetParam().stats_type);
    session.QueueStatsRequirements(request);
    ASSERT_EQ(reading.get_future().wait_for(std::chrono::seconds(30)), std::future_status::ready);

    GetParam().cancel(session);
    EXPECT_LT(reads, num_tiles / 2);
    ASSERT_TRUE(session.WaitForStatsTask());
    EXPECT_LT(reads, num_tiles / 2);
    EXPECT_EQ(session._out_msgs.size(), 0); // neither statistics nor an error
}

static std::vector<CancelStatsCase> CancelStatsCases() {
    auto close_file = [](StatsQueueSession& session) { session.DeleteFrame(0); };
    auto remove_region = [](StatsQueueSession& session) {
        CARTA::RemoveRegion message;
        message.set_region_id(1);
        session.OnRemoveRegion(message);
    };
    std::vector<CancelStatsCase> cases;
    for (auto type : {CARTA::StatsType::Sum, CARTA::StatsType::Median}) {
        const auto name = CARTA::StatsType_Name(type);
        cases.push_back({"CloseFileImage" + name, IMAGE_REGION_ID, type, close_file});
        cases.push_back({"CloseFileRegion" + name, 1, type, close_file});
        cases.push_back({"RemoveRegion" + name, 1, type, remove_region});
    }
    return cases;
}

INSTANTIATE_TEST_SUITE_P(RegionStatsTest, CancelStatsTest, ::testing::ValuesIn(CancelStatsCases()),
    [](const ::testing::TestParamInfo<CancelStatsCase>& info) { return info.param.name; });

TEST_F(RegionStatsTest, TestCancelledStatisticsHaveNoResults) {
    // A cancelled calculation fails without results, also when it was calculating some statistics per channel already.
    const casacore::IPosition shape(3, 2500, 2500, 2), tile(3, 1000, 1000, 1);
    TiledReadHookImage image(shape, tile);
    casacore::Array<float> pixels(shape);
    indgen(pixels);
    image.put(pixels);
    int reads(0);
    image.SetReadHook([&reads](const casacore::Slicer&) { ++reads; });
    const std::vector<CARTA::StatsType> requested = {CARTA::StatsType::Sum, CARTA::StatsType::Median};

    std::map<CARTA::StatsType, std::vector<double>> stats_values;
    ASSERT_TRUE(CalcStatsValues(stats_values, requested, image, true, [] { return false; }));
    EXPECT_EQ(stats_values.size(), 5); // the quantiles are calculated together
    const int all_reads(reads);

    for (int reads_before_cancel : {0, 1, all_reads / 2, all_reads - 1}) {
        SCOPED_TRACE(reads_before_cancel);
        reads = 0;
        stats_values.clear();
        EXPECT_FALSE(CalcStatsValues(stats_values, requested, image, true, [&] { return reads >= reads_before_cancel; }));
        EXPECT_EQ(reads, reads_before_cancel);
        EXPECT_TRUE(stats_values.empty());
    }
}

TEST_F(RegionStatsTest, TestRegionMovedDuringStatisticsIsCalculatedAgain) {
    // Move the region through RegionHandler while its statistics are read: the result for the old position is not sent, and the next
    // request calculates the new position.
    auto image = std::make_shared<ReadHookImage>(casacore::IPosition(3, 20, 20, 1));
    casacore::Array<float> pixels(image->shape());
    indgen(pixels); // pixel value x + 20 y
    image->put(pixels);
    auto frame = std::make_shared<Frame>(0, FileLoader::GetLoader(image, "read-hook-test"), "0");
    carta::RegionHandler handler;
    int region_id(-1);
    ASSERT_TRUE(SetRegion(handler, 0, region_id, {0, 0, 0, 3, 3, 3, 3, 0}, frame->CoordinateSystem(), false));
    CARTA::SetStatsRequirements_StatsConfig config;
    config.set_coordinate("z");
    config.add_stats_types(CARTA::StatsType::Mean);
    ASSERT_TRUE(handler.SetStatsRequirements(region_id, 0, frame, {config}));

    bool moved(false);
    image->SetReadHook([&](const casacore::Slicer&) {
        if (!moved) {
            moved = true;
            ASSERT_TRUE(SetRegion(handler, 0, region_id, {10, 10, 10, 13, 13, 13, 13, 10}, frame->CoordinateSystem(), false));
        }
    });
    CARTA::RegionStatsData data;
    auto receive = [&data](CARTA::RegionStatsData response) { data = response; };
    ASSERT_TRUE(handler.FillRegionStatsData(receive, region_id, 0));
    ASSERT_TRUE(moved);
    EXPECT_EQ(data.statistics_size(), 0); // calculated for the old position before the move, so dropped (#1769)

    ASSERT_TRUE(handler.FillRegionStatsData(receive, region_id, 0));
    ASSERT_EQ(data.statistics_size(), 1);
    EXPECT_DOUBLE_EQ(data.statistics(0).value(), 11.5 + 20 * 11.5);
}

TEST_F(RegionStatsTest, TestQuantilesPerChannelIgnoreInvalidPixels) {
    casacore::TempImage<float> image(casacore::TiledShape(casacore::IPosition(3, 2, 2, 2)), casacore::CoordinateUtil::defaultCoords3D());
    casacore::Array<float> pixels(image.shape(), FLOAT_NAN);
    pixels(casacore::IPosition(3, 0, 0, 0)) = 1.0;
    pixels(casacore::IPosition(3, 1, 0, 0)) = 2.0;
    pixels(casacore::IPosition(3, 0, 1, 0)) = 3.0;
    image.put(pixels);
    std::map<CARTA::StatsType, std::vector<double>> results;
    const std::vector<CARTA::StatsType> robust_stats = {
        CARTA::StatsType::Median, CARTA::StatsType::MedAbsDevMed, CARTA::StatsType::Q1, CARTA::StatsType::Q3, CARTA::StatsType::Quartile};
    ASSERT_TRUE(CalcStatsValues(results, robust_stats, image, true));
    ASSERT_EQ(results.size(), robust_stats.size());
    for (const auto& [type, values] : results) {
        ASSERT_EQ(values.size(), 2);
        EXPECT_TRUE(std::isnan(values[1]));
    }
    EXPECT_DOUBLE_EQ(results.at(CARTA::StatsType::Median)[0], 2.0);
    EXPECT_DOUBLE_EQ(results.at(CARTA::StatsType::Q1)[0], 1.0);
    EXPECT_DOUBLE_EQ(results.at(CARTA::StatsType::Q3)[0], 3.0);
    EXPECT_DOUBLE_EQ(results.at(CARTA::StatsType::Quartile)[0], 2.0);
    EXPECT_DOUBLE_EQ(results.at(CARTA::StatsType::MedAbsDevMed)[0], 1.0);

    results.clear();
    ASSERT_TRUE(CalcStatsValues(results, robust_stats, image, false));
    EXPECT_DOUBLE_EQ(results.at(CARTA::StatsType::Median)[0], 2.0);
    EXPECT_DOUBLE_EQ(results.at(CARTA::StatsType::Q1)[0], 1.0);
    EXPECT_DOUBLE_EQ(results.at(CARTA::StatsType::Q3)[0], 3.0);
    EXPECT_DOUBLE_EQ(results.at(CARTA::StatsType::Quartile)[0], 2.0);
    EXPECT_DOUBLE_EQ(results.at(CARTA::StatsType::MedAbsDevMed)[0], 1.0);
}

TEST_F(RegionStatsTest, TestImageQuantilesCachedTogether) {
    auto loader = FileLoader::GetLoader(FitsImages() / "noise_3d.fits");
    StatsCacheFrame frame(0, loader, "0");
    CARTA::SetStatsRequirements_StatsConfig config;
    config.add_stats_types(CARTA::StatsType::Median);
    ASSERT_TRUE(frame.SetStatsRequirements(IMAGE_REGION_ID, {config}));
    CARTA::RegionStatsData data;
    auto receive = [&data](CARTA::RegionStatsData response) { data = response; };
    ASSERT_TRUE(frame.FillRegionStatsData(receive, IMAGE_REGION_ID, 0));
    ASSERT_EQ(data.statistics_size(), 1);
    ASSERT_EQ(frame._image_stats.size(), 1);
    auto& cache = frame._image_stats.begin()->second;
    for (auto type : {CARTA::StatsType::Median, CARTA::StatsType::Q1, CARTA::StatsType::Q3, CARTA::StatsType::Quartile}) {
        ASSERT_TRUE(cache.count(type));
        EXPECT_TRUE(std::isfinite(cache.at(type)));
    }
    ASSERT_FALSE(cache.count(CARTA::StatsType::MedAbsDevMed));
    // Mark a cached value to prove that subsequent requests do not recalculate it.
    cache[CARTA::StatsType::Q1] = -12345.0;
    config.add_stats_types(CARTA::StatsType::Q1);
    ASSERT_TRUE(frame.SetStatsRequirements(IMAGE_REGION_ID, {config}));
    ASSERT_TRUE(frame.FillRegionStatsData(receive, IMAGE_REGION_ID, 0));
    EXPECT_DOUBLE_EQ(data.statistics(1).value(), -12345.0);
    config.add_stats_types(CARTA::StatsType::MedAbsDevMed);
    ASSERT_TRUE(frame.SetStatsRequirements(IMAGE_REGION_ID, {config}));
    ASSERT_TRUE(frame.FillRegionStatsData(receive, IMAGE_REGION_ID, 0));
    EXPECT_DOUBLE_EQ(data.statistics(1).value(), -12345.0);
    EXPECT_TRUE(std::isfinite(data.statistics(2).value()));
    EXPECT_TRUE(cache.count(CARTA::StatsType::MedAbsDevMed));
}

TEST_F(RegionStatsTest, TestFitsImageStatsRecalculateMissingStatistics) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    CARTA::SetStatsRequirements_StatsConfig basic_config;
    basic_config.add_stats_types(CARTA::StatsType::Mean);
    ASSERT_TRUE(frame->SetStatsRequirements(IMAGE_REGION_ID, {basic_config}));
    ASSERT_TRUE(frame->FillRegionStatsData([](CARTA::RegionStatsData) {}, IMAGE_REGION_ID, 0));

    auto stats_req_message = SetStatsRequirements(0, IMAGE_REGION_ID);
    std::vector<CARTA::SetStatsRequirements_StatsConfig> stats_configs = {
        stats_req_message.stats_configs().begin(), stats_req_message.stats_configs().end()};
    ASSERT_TRUE(frame->SetStatsRequirements(IMAGE_REGION_ID, stats_configs));

    CARTA::RegionStatsData stats_data;
    ASSERT_TRUE(frame->FillRegionStatsData([&stats_data](CARTA::RegionStatsData data) { stats_data = data; }, IMAGE_REGION_ID, 0));

    CheckRobustStatistics(stats_data, FitsDataReader(image_path).ReadXY());
}

TEST_F(RegionStatsTest, TestHdf5ImageStatsRecalculateMissingStatistics) {
    auto image_path = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader = carta::FileLoader::GetLoader(image_path);
    auto frame = std::make_shared<StatsCacheFrame>(0, loader, "0");

    CARTA::SetStatsRequirements_StatsConfig basic_config;
    basic_config.add_stats_types(CARTA::StatsType::Mean);
    ASSERT_TRUE(frame->SetStatsRequirements(IMAGE_REGION_ID, {basic_config}));
    CARTA::RegionStatsData stats_data;
    ASSERT_TRUE(frame->FillRegionStatsData([&stats_data](CARTA::RegionStatsData data) { stats_data = data; }, IMAGE_REGION_ID, 0));
    auto& loader_stats = loader->GetImageStats(0, 0);
    ASSERT_TRUE(loader_stats.full);
    const double cached_mean = loader_stats.basic_stats.at(CARTA::StatsType::Mean);
    ASSERT_EQ(stats_data.statistics_size(), 1);
    // The loader statistics answer the request, so nothing is calculated or cached.
    ASSERT_TRUE(frame->_image_stats.empty());

    auto stats_req_message = SetStatsRequirements(0, IMAGE_REGION_ID);
    std::vector<CARTA::SetStatsRequirements_StatsConfig> stats_configs = {
        stats_req_message.stats_configs().begin(), stats_req_message.stats_configs().end()};
    ASSERT_TRUE(frame->SetStatsRequirements(IMAGE_REGION_ID, stats_configs));

    ASSERT_TRUE(frame->FillRegionStatsData([&stats_data](CARTA::RegionStatsData data) { stats_data = data; }, IMAGE_REGION_ID, 0));
    auto mean_stat = std::find_if(stats_data.statistics().begin(), stats_data.statistics().end(),
        [](const CARTA::StatisticsValue& value) { return value.stats_type() == CARTA::StatsType::Mean; });
    ASSERT_NE(mean_stat, stats_data.statistics().end());
    EXPECT_DOUBLE_EQ(mean_stat->value(), cached_mean);
    ASSERT_EQ(frame->_image_stats.size(), 1);
    EXPECT_DOUBLE_EQ(frame->_image_stats.begin()->second.at(CARTA::StatsType::Mean), cached_mean);

    CheckRobustStatistics(stats_data, Hdf5DataReader(image_path).ReadXY());
}

TEST_F(RegionStatsTest, TestHdf5FluxDensityUsesPrecomputedStatistics) {
    auto loader = carta::FileLoader::GetLoader(Hdf5Images() / "noise_10px_10px.hdf5");
    auto frame = std::make_shared<Frame>(0, loader, "0");
    auto& cached_stats = loader->GetImageStats(0, 0);
    ASSERT_TRUE(cached_stats.full);
    // The loader provides FluxDensity with the other precomputed statistics.
    ASSERT_EQ(cached_stats.basic_stats.count(CARTA::StatsType::FluxDensity), 1);
    const double expected_flux = cached_stats.basic_stats.at(CARTA::StatsType::FluxDensity);
    // A marker distinguishes the precomputed path from recalculating image pixels.
    const double cached_mean = -12345.0;
    cached_stats.basic_stats[CARTA::StatsType::Mean] = cached_mean;

    CARTA::SetStatsRequirements_StatsConfig config;
    config.add_stats_types(CARTA::StatsType::Mean);
    config.add_stats_types(CARTA::StatsType::FluxDensity);
    ASSERT_TRUE(frame->SetStatsRequirements(IMAGE_REGION_ID, {config}));

    CARTA::RegionStatsData stats_data;
    ASSERT_TRUE(frame->FillRegionStatsData([&stats_data](CARTA::RegionStatsData data) { stats_data = data; }, IMAGE_REGION_ID, 0));
    ASSERT_EQ(stats_data.statistics_size(), 2);
    EXPECT_DOUBLE_EQ(stats_data.statistics(0).value(), cached_mean);
    EXPECT_DOUBLE_EQ(stats_data.statistics(1).value(), expected_flux);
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

TEST_F(RegionStatsTest, TestQuantileStatisticsReadLargeImageInTiles) {
    // The quantiles need several passes over the data. Holding a large image in memory for them used several times its size,
    // so they read it a tile at a time, as the basic statistics do.
    const casacore::IPosition shape(3, 2500, 2500, 2), tile(3, 1000, 1000, 1);
    auto image = std::make_shared<TiledReadHookImage>(shape, tile);
    casacore::Array<float> pixels(shape);
    indgen(pixels);
    image->put(pixels);
    const std::vector<float> values(pixels.begin(), pixels.end());
    const size_t plane_size = shape[0] * shape[1];
    const std::vector<CARTA::StatsType> requested = {
        CARTA::StatsType::Median, CARTA::StatsType::Q1, CARTA::StatsType::Q3, CARTA::StatsType::Quartile, CARTA::StatsType::MedAbsDevMed};

    for (bool per_channel : {false, true}) {
        SCOPED_TRACE(per_channel ? "per channel" : "whole image");
        size_t largest_read(0);
        image->SetReadHook(
            [&](const casacore::Slicer& section) { largest_read = std::max<size_t>(largest_read, section.length().product()); });
        std::map<CARTA::StatsType, std::vector<double>> stats_values;
        ASSERT_TRUE(CalcStatsValues(stats_values, requested, *image, per_channel));
        image->SetReadHook(nullptr);
        EXPECT_GT(largest_read, 0);
        EXPECT_LE(largest_read, tile.product());

        std::vector<std::vector<float>> expected_pixels;
        if (per_channel) {
            expected_pixels = {{values.begin(), values.begin() + plane_size}, {values.begin() + plane_size, values.end()}};
        } else {
            expected_pixels = {values};
        }
        for (size_t i = 0; i < expected_pixels.size(); ++i) {
            for (const auto& [type, value] : ExpectedStatistics(expected_pixels[i])) {
                ASSERT_EQ(stats_values[type].size(), expected_pixels.size()) << CARTA::StatsType_Name(type);
                EXPECT_DOUBLE_EQ(stats_values[type][i], value) << CARTA::StatsType_Name(type) << " " << i;
            }
        }
    }
}

INSTANTIATE_TEST_SUITE_P(RegionStatsTest, FluxDensityImageStatsTest, ::testing::ValuesIn(FluxDensityCases()), FluxDensityCaseName);

TEST_F(RegionStatsTest, Issue1641ConcurrentSameCacheEntry) {
    auto image_path = FitsImages() / "500x500.fits";
    std::vector<float> points = {25.0, 25.0, 25.0, 475.0, 475.0, 475.0, 475.0, 25.0}; // large region for longer calculation

    // Reference result calculated by a single thread
    CARTA::RegionStatsData reference;
    ASSERT_TRUE(RegionStats(image_path, points, reference));

    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, points, frame->CoordinateSystem(), false));
    auto stats_req_message = SetStatsRequirements(file_id, region_id);
    std::vector<CARTA::SetStatsRequirements_StatsConfig> stats_configs = {
        stats_req_message.stats_configs().begin(), stats_req_message.stats_configs().end()};
    ASSERT_TRUE(region_handler.SetStatsRequirements(region_id, file_id, frame, stats_configs));

    constexpr int num_threads = 8;
    std::vector<CARTA::RegionStatsData> results(num_threads);
    std::vector<int> succeeded(num_threads, 0);
    std::atomic<bool> start(false);
    std::vector<std::thread> threads;
    for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back([&, i]() {
            while (!start.load()) {
                std::this_thread::yield();
            }
            succeeded[i] =
                region_handler.FillRegionStatsData([&](CARTA::RegionStatsData stats_data) { results[i] = stats_data; }, region_id, file_id);
        });
    }
    start = true;
    for (auto& thread : threads) {
        thread.join();
    }

    // All threads share one cache entry, so results must be identical.
    for (int i = 0; i < num_threads; ++i) {
        ASSERT_TRUE(succeeded[i]);
        ASSERT_GT(results[i].statistics_size(), 0);
        ASSERT_EQ(results[i].SerializeAsString(), results[0].SerializeAsString());
    }

    // Compare with the separately calculated reference. Sums may be calculated in parallel,
    // so values can differ from an independent calculation in the last bits.
    ASSERT_EQ(results[0].statistics_size(), reference.statistics_size());
    for (int i = 0; i < reference.statistics_size(); ++i) {
        const auto& statistic = results[0].statistics(i);
        const auto& expected = reference.statistics(i);
        ASSERT_EQ(statistic.stats_type(), expected.stats_type());
        if (std::isnan(expected.value())) {
            ASSERT_TRUE(std::isnan(statistic.value()));
        } else {
            ASSERT_NEAR(statistic.value(), expected.value(), 1e-9 * std::max(1.0, std::abs(expected.value())));
        }
    }
}

TEST_F(RegionStatsTest, OldRegionResultNotCachedAfterClear) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    int file_id(0), region_id(1);
    CARTA::SetStatsRequirements_StatsConfig config;
    config.add_stats_types(CARTA::StatsType::NumPixels);
    RegionStatistics region_statistics(region_id, file_id, {config});

    // Old region is 2x2 pixels, new region is 4x4 pixels
    StokesSource stokes_source(0, AxisRange(0));
    auto shape = frame->ImageShape();
    casacore::IPosition blc(shape.size(), 0), old_trc(shape.size(), 0), new_trc(shape.size(), 0);
    old_trc(0) = old_trc(1) = 1;
    new_trc(0) = new_trc(1) = 3;
    StokesRegion old_region(stokes_source, casacore::ImageRegion(casacore::LCBox(blc, old_trc, shape)));
    StokesRegion new_region(stokes_source, casacore::ImageRegion(casacore::LCBox(blc, new_trc, shape)));

    // Region changes (cache cleared) after old region request gets its cache entry, but before it stores the result
    auto old_cache = region_statistics.GetCacheEntry(file_id, stokes_source, 0);
    region_statistics.ClearCache();
    CARTA::RegionStatsData data;
    ASSERT_TRUE(region_statistics.GetRegionStatsData(file_id, frame, config, old_region, old_cache, data));
    ASSERT_EQ(data.statistics(0).value(), 4);

    // Next request must not use the old region result
    auto new_cache = region_statistics.GetCacheEntry(file_id, stokes_source, 0);
    ASSERT_TRUE(region_statistics.GetRegionStatsData(file_id, frame, config, new_region, new_cache, data));
    ASSERT_EQ(data.statistics(0).value(), 16);
}

TEST_F(RegionStatsTest, ClosedFileResultNotCached) {
    const std::vector<float> points = {1, 1, 1, 4, 4, 4, 4, 1};
    auto old_path = FitsImages() / "noise_3d.fits";
    auto new_path = FitsImages() / "noise_10px_10px.fits";
    CARTA::RegionStatsData old_expected, new_expected;
    ASSERT_TRUE(RegionStats(old_path, points, old_expected));
    ASSERT_TRUE(RegionStats(new_path, points, new_expected));
    ASSERT_NE(old_expected.statistics(1).value(), new_expected.statistics(1).value());

    std::shared_ptr<Frame> old_frame(new Frame(0, carta::FileLoader::GetLoader(old_path), "0"));
    std::shared_ptr<Frame> new_frame(new Frame(0, carta::FileLoader::GetLoader(new_path), "0"));
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, points, old_frame->CoordinateSystem(), false));
    auto config = SetStatsRequirements(file_id, region_id).stats_configs(0);

    // Close the file between the results of two configs, as when it is closed while a worker calculates statistics
    ASSERT_TRUE(region_handler.SetStatsRequirements(region_id, file_id, old_frame, {config, config}));
    // on another thread, since closing waits for the calculation to stop
    int num_results(0);
    std::thread close_file;
    region_handler.FillRegionStatsData(
        [&](CARTA::RegionStatsData data) {
            if (++num_results == 1) {
                close_file = std::thread([&] {
                    old_frame->WaitForTaskCancellation();
                    region_handler.RemoveFrame(file_id);
                });
                while (old_frame->IsConnected()) {
                    std::this_thread::yield();
                }
            }
        },
        region_id, file_id);
    ASSERT_TRUE(close_file.joinable());
    close_file.join();
    EXPECT_EQ(num_results, 1);

    // Another file with the same id must not use the statistics of the closed file
    ASSERT_TRUE(region_handler.SetStatsRequirements(region_id, file_id, new_frame, {config}));
    CARTA::RegionStatsData data;
    ASSERT_TRUE(region_handler.FillRegionStatsData([&](CARTA::RegionStatsData stats_data) { data = stats_data; }, region_id, file_id));
    EXPECT_EQ(data.statistics(1).value(), new_expected.statistics(1).value());
}

TEST_F(RegionStatsTest, CachedStatsHaveEveryRequestedType) {
    // Statistics cached for some types must not be used for a request with other types (#1769)
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, {1, 1, 1, 4, 4, 4, 4, 1}, csys, false));

    auto request = [&](const std::vector<CARTA::StatsType>& types) {
        CARTA::SetStatsRequirements_StatsConfig config;
        config.set_coordinate("z");
        for (auto type : types) {
            config.add_stats_types(type);
        }
        EXPECT_TRUE(region_handler.SetStatsRequirements(region_id, file_id, frame, {config}));
        std::map<CARTA::StatsType, double> values;
        EXPECT_TRUE(region_handler.FillRegionStatsData(
            [&](CARTA::RegionStatsData data) {
                for (const auto& statistic : data.statistics()) {
                    values[statistic.stats_type()] = statistic.value();
                }
            },
            region_id, file_id));
        return values;
    };

    auto empty = request({});
    EXPECT_TRUE(empty.empty());

    auto mean_only = request({CARTA::StatsType::Mean});
    ASSERT_TRUE(std::isfinite(mean_only[CARTA::StatsType::Mean]));

    auto values = request({CARTA::StatsType::Mean, CARTA::StatsType::NumPixels, CARTA::StatsType::Max});
    EXPECT_EQ(values[CARTA::StatsType::Mean], mean_only[CARTA::StatsType::Mean]);
    EXPECT_EQ(values[CARTA::StatsType::NumPixels], 16);
    EXPECT_TRUE(std::isfinite(values[CARTA::StatsType::Max]));

    // Types calculated before are still cached with the new ones
    auto again = request({CARTA::StatsType::Max, CARTA::StatsType::Mean});
    EXPECT_EQ(again[CARTA::StatsType::Max], values[CARTA::StatsType::Max]);
    EXPECT_EQ(again[CARTA::StatsType::Mean], values[CARTA::StatsType::Mean]);
}

TEST_F(RegionStatsTest, StatsOfOldRegionNotSentAfterStatsOfNewRegion) {
    // Threads calculate the statistics of a region while it is resized. A result for the old region must not be sent after
    // a result for the new region (#1769).
    auto image_path = FitsImages() / "500x500.fits";
    std::vector<float> points_a = {100, 100, 100, 200, 200, 200, 200, 100};
    std::vector<float> points_b = {100, 100, 100, 300, 300, 300, 300, 100};
    CARTA::RegionStatsData expected_b;
    ASSERT_TRUE(RegionStats(image_path, points_b, expected_b));
    double num_pixels_b = expected_b.statistics(0).value();

    auto frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(image_path), "0");
    auto csys = frame->CoordinateSystem();
    const int file_id(0), rounds(100), num_threads(3);
    int old_last(0);
    for (int round = 0; round < rounds; ++round) {
        carta::RegionHandler region_handler;
        int region_id(-1);
        ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, points_a, csys, false));
        auto stats_req = SetStatsRequirements(file_id, region_id);
        std::vector<CARTA::SetStatsRequirements_StatsConfig> configs = {stats_req.stats_configs().begin(), stats_req.stats_configs().end()};
        ASSERT_TRUE(region_handler.SetStatsRequirements(region_id, file_id, frame, configs));

        std::mutex sent_mutex;
        std::vector<double> sent_num_pixels; // in the order the messages were sent
        auto send = [&](CARTA::RegionStatsData data) {
            std::lock_guard<std::mutex> guard(sent_mutex);
            sent_num_pixels.push_back(data.statistics(0).value());
        };

        // A thread may be paused between its calculation and its message
        auto slow_send = [&](CARTA::RegionStatsData data) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            send(data);
        };

        std::atomic<int> started(0);
        std::vector<std::thread> threads;
        for (int t = 0; t < num_threads; ++t) {
            threads.emplace_back([&]() {
                ++started;
                region_handler.FillRegionStatsData(slow_send, region_id, file_id);
            });
        }
        while (started < num_threads) {
            std::this_thread::yield();
        }
        int id(region_id);
        ASSERT_TRUE(SetRegion(region_handler, file_id, id, points_b, csys, false));
        region_handler.FillRegionStatsData(send, region_id, file_id);
        for (auto& thread : threads) {
            thread.join();
        }

        ASSERT_FALSE(sent_num_pixels.empty());
        old_last += (sent_num_pixels.back() != num_pixels_b);
    }
    EXPECT_EQ(old_last, 0);
}

TEST_F(RegionStatsTest, CachedImageStatsHaveEveryRequestedType) {
    // Image statistics cached for some types must not be used for a request with other types (#1769)
    auto loader = carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"); // 10x10x10, no statistics in the file
    auto frame = std::make_shared<Frame>(0, loader, "0");

    auto request = [&](const std::vector<CARTA::StatsType>& types) {
        CARTA::SetStatsRequirements_StatsConfig config;
        config.set_coordinate("z");
        for (auto type : types) {
            config.add_stats_types(type);
        }
        EXPECT_TRUE(frame->SetStatsRequirements(IMAGE_REGION_ID, {config}));
        std::map<CARTA::StatsType, double> values;
        EXPECT_TRUE(frame->FillRegionStatsData(
            [&](CARTA::RegionStatsData data) {
                for (const auto& statistic : data.statistics()) {
                    values[statistic.stats_type()] = statistic.value();
                }
            },
            IMAGE_REGION_ID, 0));
        return values;
    };

    auto empty = request({});
    EXPECT_TRUE(empty.empty());

    auto mean_only = request({CARTA::StatsType::Mean});
    ASSERT_TRUE(std::isfinite(mean_only[CARTA::StatsType::Mean]));

    // Disjoint types must calculate the missing ones without discarding types cached before
    auto disjoint = request({CARTA::StatsType::NumPixels, CARTA::StatsType::Max});
    EXPECT_EQ(disjoint[CARTA::StatsType::NumPixels], 100);
    EXPECT_TRUE(std::isfinite(disjoint[CARTA::StatsType::Max]));

    auto values = request({CARTA::StatsType::Mean, CARTA::StatsType::Max});
    EXPECT_EQ(values[CARTA::StatsType::Mean], mean_only[CARTA::StatsType::Mean]);
    EXPECT_EQ(values[CARTA::StatsType::Max], disjoint[CARTA::StatsType::Max]);
}

TEST_F(RegionStatsTest, RegionUpdatedBeforeStatsCacheCleared) {
    auto frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0");
    carta::RegionHandler handler;
    int file_id(0), region_id(-1);
    ASSERT_TRUE(SetRegion(handler, file_id, region_id, {1, 1, 1, 4, 4, 4, 4, 1}, frame->CoordinateSystem(), false));
    CARTA::SetStatsRequirements_StatsConfig config;
    config.set_coordinate("z");
    config.add_stats_types(CARTA::StatsType::NumPixels);
    ASSERT_TRUE(handler.SetStatsRequirements(region_id, file_id, frame, {config}));
    auto pixels = [&]() {
        double count = -1;
        handler.FillRegionStatsData([&](CARTA::RegionStatsData data) { count = data.statistics(0).value(); }, region_id, file_id);
        return count;
    };
    ASSERT_EQ(pixels(), 16);

    // Pause SetRegion between UpdateRegion and ClearRegionCache. A reader already sees the new geometry.
    auto region = handler.GetRegion(region_id);
    ASSERT_TRUE(region);
    auto state = region->GetRegionState();
    state.control_points = {Message::Point(1, 1), Message::Point(1, 2), Message::Point(2, 2), Message::Point(2, 1)};
    ASSERT_TRUE(region->UpdateRegion(state));
    EXPECT_EQ(pixels(), 4);
}

TEST_F(RegionStatsTest, ImageStatsRequirementsReplacedDuringCallback) {
    auto frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0");
    auto config = [](CARTA::StatsType type) {
        CARTA::SetStatsRequirements_StatsConfig result;
        result.set_coordinate("z");
        result.add_stats_types(type);
        return result;
    };
    auto mean = config(CARTA::StatsType::Mean);
    auto sum = config(CARTA::StatsType::Sum);
    auto maximum = config(CARTA::StatsType::Max);
    ASSERT_TRUE(frame->SetStatsRequirements(IMAGE_REGION_ID, {mean, sum}));
    std::vector<CARTA::StatsType> sent;
    auto send = [&](CARTA::RegionStatsData data) {
        ASSERT_EQ(data.statistics_size(), 1);
        sent.push_back(data.statistics(0).stats_type());
        if (sent.size() == 1) {
            EXPECT_TRUE(frame->SetStatsRequirements(IMAGE_REGION_ID, {mean, maximum}));
        }
    };
    ASSERT_TRUE(frame->FillRegionStatsData(send, IMAGE_REGION_ID, 0));
    EXPECT_THAT(sent, ::testing::ElementsAre(CARTA::StatsType::Mean, CARTA::StatsType::Sum));
    sent.clear();
    ASSERT_TRUE(frame->FillRegionStatsData(send, IMAGE_REGION_ID, 0));
    EXPECT_THAT(sent, ::testing::ElementsAre(CARTA::StatsType::Mean, CARTA::StatsType::Max));
}

TEST_F(RegionStatsTest, IncompleteLoaderStatsFallBackToImage) {
    auto loader = carta::FileLoader::GetLoader(Hdf5Images() / "noise_iquv.hdf5");
    Frame frame(0, loader, "0");
    auto& loaded = loader->GetImageStats(0, 0);
    ASSERT_TRUE(loaded.full);
    // Model a requested type absent from the HDF5 basic statistics.
    double expected = loaded.basic_stats.at(CARTA::NumPixels);
    ASSERT_GT(expected, 0);
    loaded.basic_stats.erase(CARTA::NumPixels);
    CARTA::SetStatsRequirements_StatsConfig config;
    config.set_coordinate("z");
    config.add_stats_types(CARTA::Mean);
    config.add_stats_types(CARTA::NumPixels);
    ASSERT_TRUE(frame.SetStatsRequirements(IMAGE_REGION_ID, {config}));
    for (int i = 0; i < 2; ++i) {
        CARTA::RegionStatsData data;
        ASSERT_TRUE(frame.FillRegionStatsData([&](CARTA::RegionStatsData result) { data = result; }, IMAGE_REGION_ID, 0));
        ASSERT_EQ(data.statistics_size(), 2);
        EXPECT_EQ(data.statistics(1).value(), expected);
    }
}
