/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <thread>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Region/Region.h"
#include "Region/RegionHandler.h"
#include "src/Frame/Frame.h"

using namespace carta;

class RegionMatchedTest : public ::testing::Test {
public:
    static bool SetRegion(carta::RegionHandler& region_handler, int file_id, int& region_id, CARTA::RegionType type,
        const std::vector<float>& points, float rotation, std::shared_ptr<casacore::CoordinateSystem> csys) {
        std::vector<CARTA::Point> control_points;
        for (auto i = 0; i < points.size(); i += 2) {
            control_points.push_back(Message::Point(points[i], points[i + 1]));
        }

        // Define RegionState and set region (region_id updated)
        RegionState region_state(file_id, type, control_points, rotation);
        return region_handler.SetRegion(region_id, region_state, csys);
    }
};

TEST_F(RegionMatchedTest, TestMatchedImageRectangleLCRegion) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set rectangle in frame 0
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::RECTANGLE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame0->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>

    // Get Region as 2D LCRegion in frame1
    file_id = 1;
    csys = frame1->CoordinateSystem();
    auto image_shape = frame1->ImageShape();
    auto lc_region = region->GetLCRegion(file_id, csys, image_shape);

    // Check LCRegion
    ASSERT_TRUE(lc_region); // shared_ptr<casacore::LCRegion>
    ASSERT_EQ(lc_region->ndim(), image_shape.size());
    ASSERT_EQ(lc_region->latticeShape(), image_shape);
    ASSERT_EQ(lc_region->shape(), casacore::IPosition(2, 5, 3));
}

TEST_F(RegionMatchedTest, TestConcurrentMatchedImageRectangleLCRegions) {
    // A light curve asks for one region's statistics in several matched images at once, so the backend converts the same
    // region to each image in parallel threads. Every conversion must give the mask of a single-threaded conversion.
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    std::shared_ptr<Frame> frame0(new Frame(0, carta::FileLoader::GetLoader(image_path0), "0"));
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    const int num_images(8);
    std::vector<std::shared_ptr<Frame>> frames;
    for (int i = 0; i < num_images; ++i) {
        frames.emplace_back(new Frame(i + 1, carta::FileLoader::GetLoader(image_path1), "0"));
    }
    auto image_shape = frames[0]->ImageShape();
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};

    // Expected mask from one conversion
    carta::RegionHandler expected_handler;
    int expected_id(-1);
    ASSERT_TRUE(SetRegion(expected_handler, 0, expected_id, CARTA::RegionType::RECTANGLE, points, 0.0, frame0->CoordinateSystem()));
    auto expected_region = expected_handler.GetRegion(expected_id)->GetLCRegion(1, frames[0]->CoordinateSystem(), image_shape);
    ASSERT_TRUE(expected_region);
    auto expected_mask = expected_region->get();
    auto expected_box = expected_region->boundingBox();

    // New regions start with an empty converter, so each round races on its first conversion.
    for (int round = 0; round < 50; ++round) {
        carta::RegionHandler region_handler;
        int region_id(-1);
        ASSERT_TRUE(SetRegion(region_handler, 0, region_id, CARTA::RegionType::RECTANGLE, points, 0.0, frame0->CoordinateSystem()));
        auto region = region_handler.GetRegion(region_id);
        ASSERT_TRUE(region);

        std::vector<std::shared_ptr<casacore::LCRegion>> lc_regions(num_images);
        std::vector<std::thread> threads;
        for (int i = 0; i < num_images; ++i) {
            threads.emplace_back([&, i]() { lc_regions[i] = region->GetLCRegion(i + 1, frames[i]->CoordinateSystem(), image_shape); });
        }
        for (auto& thread : threads) {
            thread.join();
        }

        for (int i = 0; i < num_images; ++i) {
            ASSERT_TRUE(lc_regions[i]) << "round " << round << " image " << i + 1;
            ASSERT_EQ(lc_regions[i]->boundingBox().start(), expected_box.start()) << "round " << round << " image " << i + 1;
            ASSERT_EQ(lc_regions[i]->shape(), expected_region->shape()) << "round " << round << " image " << i + 1;
            ASSERT_TRUE(casacore::allEQ(lc_regions[i]->get(), expected_mask)) << "round " << round << " image " << i + 1;
        }
    }
}

TEST_F(RegionMatchedTest, TestConcurrentReferenceImageRectangleLCRegions) {
    // The region's own image can be asked for its LCRegion by several threads at once, such as a stats request arriving while
    // stats are sent for a region change. Each thread must get the region, none an empty result.
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    std::shared_ptr<Frame> frame0(new Frame(0, carta::FileLoader::GetLoader(image_path0), "0"));
    auto csys = frame0->CoordinateSystem();
    auto image_shape = frame0->ImageShape();
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    const int num_threads(8);

    for (int round = 0; round < 3000; ++round) {
        carta::RegionHandler region_handler;
        int region_id(-1);
        ASSERT_TRUE(SetRegion(region_handler, 0, region_id, CARTA::RegionType::RECTANGLE, points, 0.0, csys));
        auto region = region_handler.GetRegion(region_id);
        ASSERT_TRUE(region);

        std::vector<std::shared_ptr<casacore::LCRegion>> lc_regions(num_threads);
        std::vector<std::thread> threads;
        for (int i = 0; i < num_threads; ++i) {
            threads.emplace_back([&, i]() { lc_regions[i] = region->GetLCRegion(0, csys, image_shape); });
        }
        for (auto& thread : threads) {
            thread.join();
        }

        for (int i = 0; i < num_threads; ++i) {
            ASSERT_TRUE(lc_regions[i]) << "round " << round << " thread " << i;
            ASSERT_EQ(lc_regions[i]->shape(), casacore::IPosition(2, 5, 3)) << "round " << round << " thread " << i;
        }
    }
}

TEST_F(RegionMatchedTest, TestConcurrentMatchedImageRegionStats) {
    // A light curve sets stats requirements for one region in several matched images at once, each in its own thread, and
    // each thread then sends the statistics. Every image must get the statistics of a single-threaded request.
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    std::shared_ptr<Frame> frame0(new Frame(0, carta::FileLoader::GetLoader(image_path0), "0"));
    // FITS, not HDF5: the HDF5 library may not be built thread-safe.
    auto image_path1 = FitsImages() / "noise_10px_10px.fits";
    const int num_images(8);
    std::vector<std::shared_ptr<Frame>> frames;
    for (int i = 0; i < num_images; ++i) {
        frames.emplace_back(new Frame(i + 1, carta::FileLoader::GetLoader(image_path1), "0"));
    }
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    CARTA::SetStatsRequirements_StatsConfig stats_config;
    stats_config.set_coordinate("z");
    stats_config.add_stats_types(CARTA::StatsType::NumPixels);
    stats_config.add_stats_types(CARTA::StatsType::Sum);
    std::vector<CARTA::SetStatsRequirements_StatsConfig> stats_configs = {stats_config};

    auto get_stats = [&](carta::RegionHandler& handler, int region_id, int image_index) {
        std::vector<double> values;
        int file_id(image_index + 1);
        if (handler.SetStatsRequirements(region_id, file_id, frames[image_index], stats_configs)) {
            handler.FillRegionStatsData(
                [&](CARTA::RegionStatsData data) {
                    for (const auto& statistic : data.statistics()) {
                        values.push_back(statistic.value());
                    }
                },
                region_id, file_id);
        }
        return values;
    };

    // Expected statistics from one request
    carta::RegionHandler expected_handler;
    int expected_id(-1);
    ASSERT_TRUE(SetRegion(expected_handler, 0, expected_id, CARTA::RegionType::RECTANGLE, points, 0.0, frame0->CoordinateSystem()));
    auto expected_values = get_stats(expected_handler, expected_id, 0);
    ASSERT_EQ(expected_values.size(), 2);

    for (int round = 0; round < 50; ++round) {
        carta::RegionHandler region_handler;
        int region_id(-1);
        ASSERT_TRUE(SetRegion(region_handler, 0, region_id, CARTA::RegionType::RECTANGLE, points, 0.0, frame0->CoordinateSystem()));

        std::vector<std::vector<double>> values(num_images);
        std::vector<std::thread> threads;
        for (int i = 0; i < num_images; ++i) {
            threads.emplace_back([&, i]() { values[i] = get_stats(region_handler, region_id, i); });
        }
        for (auto& thread : threads) {
            thread.join();
        }

        for (int i = 0; i < num_images; ++i) {
            ASSERT_FALSE(values[i].empty()) << "round " << round << " image " << i + 1;
            for (int j = 0; j < expected_values.size(); ++j) {
                ASSERT_DOUBLE_EQ(values[i][j], expected_values[j]) << "round " << round << " image " << i + 1;
            }
        }
    }
}

TEST_F(RegionMatchedTest, TestMatchedImageRotboxLCRegion) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set rectangle in frame 0
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::RECTANGLE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(30.0);
    auto csys = frame0->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>

    // Get Region as 2D LCRegion in frame1
    file_id = 1;
    csys = frame1->CoordinateSystem();
    auto image_shape = frame1->ImageShape();
    auto lc_region = region->GetLCRegion(file_id, csys, image_shape);

    // Check LCRegion
    ASSERT_TRUE(lc_region); // shared_ptr<casacore::LCRegion>
    ASSERT_EQ(lc_region->ndim(), image_shape.size());
    ASSERT_EQ(lc_region->latticeShape(), image_shape);
    ASSERT_EQ(lc_region->shape(), casacore::IPosition(2, 5, 5));
}

TEST_F(RegionMatchedTest, TestMatchedImageEllipseLCRegion) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set region in frame0
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::ELLIPSE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame0->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>

    // Get Region as 2D LCRegion in frame1
    file_id = 1;
    csys = frame1->CoordinateSystem();
    auto image_shape = frame1->ImageShape();
    auto lc_region = region->GetLCRegion(file_id, csys, image_shape);

    // Check LCRegion
    ASSERT_TRUE(lc_region); // shared_ptr<casacore::LCRegion>
    ASSERT_EQ(lc_region->ndim(), image_shape.size());
    ASSERT_EQ(lc_region->latticeShape(), image_shape);
    ASSERT_EQ(lc_region->shape(), casacore::IPosition(2, 7, 9));
}

TEST_F(RegionMatchedTest, TestMatchedImagePolygonLCRegion) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set region in frame0
    carta::RegionHandler region_handler;
    int file_id0(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::POLYGON;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0, 1.0, 6.0, 3.0, 8.0};
    float rotation(0.0);
    auto csys0 = frame0->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id0, region_id, region_type, points, rotation, csys0);
    ASSERT_TRUE(ok);
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>

    // Get Region as 2D LCRegion in frame1
    int file_id1(1);
    auto csys1 = frame1->CoordinateSystem();
    auto image_shape = frame1->ImageShape();
    auto lc_region = region->GetLCRegion(file_id1, csys1, image_shape);

    // Check LCRegion
    ASSERT_TRUE(lc_region); // shared_ptr<casacore::LCRegion>
    ASSERT_EQ(lc_region->ndim(), image_shape.size());
    ASSERT_EQ(lc_region->latticeShape(), image_shape);
    ASSERT_EQ(lc_region->shape(), casacore::IPosition(2, 5, 6));

    // Set polygon with very short segment which is does not have points added in matched region approximation.
    region_id = -1;
    std::vector<float> points2 = {5.0, 5.0, 4.0, 3.0, 4.0, 3.01, 1.0, 6.0, 3.0, 8.0};
    ok = SetRegion(region_handler, file_id0, region_id, region_type, points2, rotation, csys0);
    ASSERT_TRUE(ok);
    region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    // Get Region as 2D LCRegion in frame1
    lc_region = region->GetLCRegion(file_id1, csys1, image_shape);
    ASSERT_TRUE(lc_region); // shared_ptr<casacore::LCRegion>
}

TEST_F(RegionMatchedTest, TestMatchedImagePointRecord) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set region in frame0
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::POINT;
    std::vector<float> points = {4.0, 2.0};
    float rotation(0.0);
    auto csys = frame0->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>

    // Get Region as casacore::Record in frame1
    file_id = 1;
    csys = frame1->CoordinateSystem();
    auto image_shape = frame1->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);

    // Check record
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "LCBox"); // box with blc = trc
    ASSERT_TRUE(region_record.asBool("oneRel"));        // 1-based pixels
    auto blc = region_record.asArrayFloat("blc").tovector();
    auto trc = region_record.asArrayFloat("trc").tovector();
    ASSERT_EQ(blc.size(), 2);
    ASSERT_EQ(trc.size(), 2);
    ASSERT_FLOAT_EQ(blc[0], points[0] + 1.0);
    ASSERT_FLOAT_EQ(blc[1], points[1] + 1.0);
    ASSERT_FLOAT_EQ(trc[0], points[0] + 1.0);
    ASSERT_FLOAT_EQ(trc[1], points[1] + 1.0);
}

TEST_F(RegionMatchedTest, TestMatchedImageLineRecord) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set region in frame0
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::LINE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame0->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>

    // Get Region as casacore::Record in frame1
    file_id = 1;
    csys = frame1->CoordinateSystem();
    auto image_shape = frame1->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);

    // Check record
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "line");
    ASSERT_FALSE(region_record.asBool("oneRel"));
    auto x = region_record.asArrayDouble("x").tovector();
    auto y = region_record.asArrayDouble("y").tovector();
    ASSERT_EQ(x.size(), 2);
    ASSERT_EQ(y.size(), 2);
    ASSERT_FLOAT_EQ(x[0], points[0]);
    ASSERT_FLOAT_EQ(x[1], points[2]);
    ASSERT_FLOAT_EQ(y[0], points[1]);
    ASSERT_FLOAT_EQ(y[1], points[3]);
}

TEST_F(RegionMatchedTest, TestMatchedImageRectangleRecord) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set region in frame0
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::RECTANGLE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame0->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>

    // Get Region as casacore::Record in frame1
    file_id = 1;
    csys = frame1->CoordinateSystem();
    auto image_shape = frame1->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);

    // Check record
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "LCPolygon"); // box corners set as polygon
    ASSERT_TRUE(region_record.asBool("oneRel"));            // 1-based pixels
    // x, y order is [blc, brc, trc, tlc, blc]
    auto x = region_record.asArrayFloat("x").tovector();
    auto y = region_record.asArrayFloat("y").tovector();
    float left_x = points[0] - (points[2] / 2.0) + 1.0;
    float right_x = points[0] + (points[2] / 2.0) + 1.0;
    float bottom_y = points[1] - (points[3] / 2.0) + 1.0;
    float top_y = points[1] + (points[3] / 2.0) + 1.0;
    ASSERT_EQ(x.size(), 5); // casacore repeats first point to close polygon
    ASSERT_EQ(y.size(), 5); // casacore repeats first point to close polygon
    ASSERT_FLOAT_EQ(x[0], left_x);
    ASSERT_FLOAT_EQ(x[1], right_x);
    ASSERT_FLOAT_EQ(y[0], bottom_y);
    ASSERT_FLOAT_EQ(y[2], top_y);
}

TEST_F(RegionMatchedTest, TestMatchedImageRotboxRecord) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set region in frame0
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::RECTANGLE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(30.0);
    auto csys = frame0->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>

    // Get Region as casacore::Record in frame1
    file_id = 1;
    csys = frame1->CoordinateSystem();
    auto image_shape = frame1->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);

    // Check record
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "LCPolygon"); // box corners set as polygon
    ASSERT_FALSE(region_record.asBool("oneRel"));
    // x, y order is [blc, brc, trc, tlc, blc]
    auto x = region_record.asArrayFloat("x").tovector();
    auto y = region_record.asArrayFloat("y").tovector();
    // keep original rectangle pixel points with rotation for export
    float left_x = points[0] - (points[2] / 2.0);
    float right_x = points[0] + (points[2] / 2.0);
    float bottom_y = points[1] - (points[3] / 2.0);
    float top_y = points[1] + (points[3] / 2.0);
    ASSERT_EQ(x.size(), 4);
    ASSERT_EQ(y.size(), 4);
    ASSERT_FLOAT_EQ(x[0], left_x);
    ASSERT_FLOAT_EQ(x[1], right_x);
    ASSERT_FLOAT_EQ(x[2], right_x);
    ASSERT_FLOAT_EQ(x[3], left_x);
    ASSERT_FLOAT_EQ(y[0], bottom_y);
    ASSERT_FLOAT_EQ(y[1], bottom_y);
    ASSERT_FLOAT_EQ(y[2], top_y);
    ASSERT_FLOAT_EQ(y[3], top_y);
}

TEST_F(RegionMatchedTest, TestMatchedImageEllipseRecord) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set region in frame0
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::ELLIPSE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame0->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>

    // Get Region as casacore::Record in frame1
    file_id = 1;
    csys = frame1->CoordinateSystem();
    auto image_shape = frame1->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);

    // Check record
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "LCEllipsoid");
    ASSERT_TRUE(region_record.asBool("oneRel")); // 1-based pixels
    auto center = region_record.asArrayFloat("center").tovector();
    ASSERT_FLOAT_EQ(center[0], points[0] + 1.0);
    ASSERT_FLOAT_EQ(center[1], points[1] + 1.0);
    auto radii = region_record.asArrayFloat("radii").tovector();
    ASSERT_FLOAT_EQ(radii[0], points[3]);
    ASSERT_FLOAT_EQ(radii[1], points[2]);
}

TEST_F(RegionMatchedTest, TestMatchedImagePolygonRecord) {
    // frame 0
    auto image_path0 = FitsImages() / "noise_10px_10px.fits";
    auto loader0 = carta::FileLoader::GetLoader(image_path0);
    std::shared_ptr<Frame> frame0(new Frame(0, loader0, "0"));
    // frame 1
    auto image_path1 = Hdf5Images() / "noise_10px_10px.hdf5";
    auto loader1 = carta::FileLoader::GetLoader(image_path1);
    std::shared_ptr<Frame> frame1(new Frame(0, loader1, "0"));

    // Set region in frame0
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::POLYGON;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0, 1.0, 6.0, 3.0, 8.0}; // 4 points
    float rotation(0.0);
    auto csys = frame0->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>

    // Get Region as casacore::Record in frame1
    file_id = 1;
    csys = frame1->CoordinateSystem();
    auto image_shape = frame1->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);

    // Check record
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "LCPolygon");
    ASSERT_TRUE(region_record.asBool("oneRel")); // 1-based pixels
    // x, y points
    auto x = region_record.asArrayFloat("x").tovector();
    auto y = region_record.asArrayFloat("y").tovector();
    ASSERT_EQ(x.size(), 5); // casacore repeats first point to close polygon
    ASSERT_EQ(y.size(), 5); // casacore repeats first point to close polygon
    ASSERT_FLOAT_EQ(x[0], points[0] + 1.0);
    ASSERT_FLOAT_EQ(x[1], points[2] + 1.0);
    ASSERT_FLOAT_EQ(x[2], points[4] + 1.0);
    ASSERT_FLOAT_EQ(x[3], points[6] + 1.0);
    ASSERT_FLOAT_EQ(y[0], points[1] + 1.0);
    ASSERT_FLOAT_EQ(y[1], points[3] + 1.0);
    ASSERT_FLOAT_EQ(y[2], points[5] + 1.0);
    ASSERT_FLOAT_EQ(y[3], points[7] + 1.0);
}
