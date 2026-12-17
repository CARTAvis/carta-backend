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

TEST_F(RegionMatchedTest, TestMatchedImageExportPreservesMask) {
    auto path = FitsImages() / "noise_10px_10px.fits";
    Frame reference(0, FileLoader::GetLoader(path), "0");
    Frame matched(1, FileLoader::GetLoader(path), "0");
    auto csys = matched.CoordinateSystem();
    auto shape = matched.ImageShape();

    // Unequal pixel scales require a polygon approximation for the mask, but export uses the direct ellipse.
    auto increment = csys->increment();
    increment[0] *= 2;
    ASSERT_TRUE(csys->setIncrement(increment));

    carta::RegionHandler handler;
    int id(-1);
    ASSERT_TRUE(SetRegion(handler, 0, id, CARTA::RegionType::ELLIPSE, {5, 5, 4, 2}, 30, reference.CoordinateSystem()));
    auto region = handler.GetRegion(id);
    ASSERT_TRUE(region);
    auto mask = region->GetLCRegion(1, csys, shape);
    ASSERT_TRUE(mask);

    for (int file_id : {1, 2}) {
        // Export after and before the first mask lookup, respectively.
        auto record = region->GetImageRegionRecord(file_id, csys, shape);
        ASSERT_FALSE(record.empty());
        auto after = region->GetLCRegion(file_id, csys, shape);
        ASSERT_TRUE(after);
        EXPECT_EQ(after->boundingBox().start(), mask->boundingBox().start()) << file_id;
        ASSERT_EQ(after->shape(), mask->shape()) << file_id;
        EXPECT_TRUE(casacore::allEQ(after->get(), mask->get())) << file_id;
    }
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

// Concurrent conversion of regions to matched images (#1675, #1678)
// Threads convert a fresh region (empty converter) at the same time, as when a light curve or matched images
// request the same region together. Every result must equal the result of a single-threaded conversion.

namespace {
struct ConcurrentCase {
    const char* name;
    CARTA::RegionType type;
    std::vector<float> points;
    float rotation;
};

void ExpectSameLCRegion(
    const std::shared_ptr<casacore::LCRegion>& actual, const std::shared_ptr<casacore::LCRegion>& expected, const std::string& message) {
    ASSERT_TRUE(actual) << message;
    ASSERT_EQ(actual->boundingBox().start(), expected->boundingBox().start()) << message;
    ASSERT_EQ(actual->shape(), expected->shape()) << message;
    ASSERT_TRUE(casacore::allEQ(actual->get(), expected->get())) << message;
}
} // namespace

TEST_F(RegionMatchedTest, TestConcurrentMatchedImageLCRegions) {
    auto reference_path = FitsImages() / "noise_10px_10px.fits";
    std::shared_ptr<Frame> reference_frame(new Frame(0, carta::FileLoader::GetLoader(reference_path), "0"));
    auto reference_csys = reference_frame->CoordinateSystem();

    // Each matched image has its own loader and coordinate system
    const int num_images(8);
    std::vector<std::shared_ptr<Frame>> frames;
    for (int i = 0; i < num_images; ++i) {
        frames.emplace_back(new Frame(i + 1, carta::FileLoader::GetLoader(reference_path), "0"));
    }
    auto image_shape = frames[0]->ImageShape();

    std::vector<ConcurrentCase> cases = {
        {"rectangle", CARTA::RegionType::RECTANGLE, {5.0, 5.0, 4.0, 3.0}, 0.0},
        {"rotbox", CARTA::RegionType::RECTANGLE, {5.0, 5.0, 6.0, 3.0}, 30.0},
        {"ellipse", CARTA::RegionType::ELLIPSE, {5.0, 5.0, 4.0, 2.0}, 20.0},
        {"polygon", CARTA::RegionType::POLYGON, {2.0, 2.0, 8.0, 3.0, 6.0, 8.0, 3.0, 6.0}, 0.0},
    };

    for (const auto& test_case : cases) {
        // Expected result from a single conversion
        carta::RegionHandler expected_handler;
        int expected_id(-1);
        ASSERT_TRUE(SetRegion(expected_handler, 0, expected_id, test_case.type, test_case.points, test_case.rotation, reference_csys));
        auto expected = expected_handler.GetRegion(expected_id)->GetLCRegion(1, frames[0]->CoordinateSystem(), image_shape);
        ASSERT_TRUE(expected) << test_case.name;

        for (int round = 0; round < 30; ++round) {
            carta::RegionHandler region_handler;
            int region_id(-1);
            ASSERT_TRUE(SetRegion(region_handler, 0, region_id, test_case.type, test_case.points, test_case.rotation, reference_csys));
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
                ExpectSameLCRegion(lc_regions[i], expected, fmt::format("{}: round {} image {}", test_case.name, round, i + 1));
                if (::testing::Test::HasFatalFailure()) {
                    return;
                }
            }
        }
    }
}

TEST_F(RegionMatchedTest, TestConcurrentMatchedImageRegionRecords) {
    // Records for export are converted from the same reference region, in the same threads as LCRegions.
    auto reference_path = FitsImages() / "noise_10px_10px.fits";
    std::shared_ptr<Frame> reference_frame(new Frame(0, carta::FileLoader::GetLoader(reference_path), "0"));
    auto reference_csys = reference_frame->CoordinateSystem();
    const int num_images(8);
    std::vector<std::shared_ptr<Frame>> frames;
    for (int i = 0; i < num_images; ++i) {
        frames.emplace_back(new Frame(i + 1, carta::FileLoader::GetLoader(reference_path), "0"));
    }
    auto image_shape = frames[0]->ImageShape();
    std::vector<float> points = {2.0, 2.0, 8.0, 3.0, 6.0, 8.0, 3.0, 6.0};

    carta::RegionHandler expected_handler;
    int expected_id(-1);
    ASSERT_TRUE(SetRegion(expected_handler, 0, expected_id, CARTA::RegionType::POLYGON, points, 0.0, reference_csys));
    auto expected = expected_handler.GetRegion(expected_id)->GetImageRegionRecord(1, frames[0]->CoordinateSystem(), image_shape);
    ASSERT_FALSE(expected.empty());

    for (int round = 0; round < 30; ++round) {
        carta::RegionHandler region_handler;
        int region_id(-1);
        ASSERT_TRUE(SetRegion(region_handler, 0, region_id, CARTA::RegionType::POLYGON, points, 0.0, reference_csys));
        auto region = region_handler.GetRegion(region_id);

        std::vector<casacore::TableRecord> records(num_images);
        std::vector<std::thread> threads;
        for (int i = 0; i < num_images; ++i) {
            threads.emplace_back(
                [&, i]() { records[i] = region->GetImageRegionRecord(i + 1, frames[i]->CoordinateSystem(), image_shape); });
        }
        for (auto& thread : threads) {
            thread.join();
        }

        for (int i = 0; i < num_images; ++i) {
            ASSERT_TRUE(casacore::allEQ(records[i].asArrayFloat("x"), expected.asArrayFloat("x")))
                << "round " << round << " image " << i + 1;
            ASSERT_TRUE(casacore::allEQ(records[i].asArrayFloat("y"), expected.asArrayFloat("y")))
                << "round " << round << " image " << i + 1;
        }
    }
}

TEST_F(RegionMatchedTest, TestConcurrentTwoRegionsOnSameMatchedImage) {
    // Two regions of one file convert to one matched image at the same time. They share the reference and the output
    // coordinate system objects, which casacore changes while it converts.
    auto reference_path = FitsImages() / "noise_10px_10px.fits";
    std::shared_ptr<Frame> reference_frame(new Frame(0, carta::FileLoader::GetLoader(reference_path), "0"));
    auto reference_csys = reference_frame->CoordinateSystem();
    std::shared_ptr<Frame> matched_frame(new Frame(1, carta::FileLoader::GetLoader(reference_path), "0"));
    auto matched_csys = matched_frame->CoordinateSystem();
    auto image_shape = matched_frame->ImageShape();

    std::vector<ConcurrentCase> cases = {
        {"polygon", CARTA::RegionType::POLYGON, {2.0, 2.0, 8.0, 3.0, 6.0, 8.0, 3.0, 6.0}, 0.0},
        {"ellipse", CARTA::RegionType::ELLIPSE, {5.0, 5.0, 4.0, 2.0}, 20.0},
        {"rotbox", CARTA::RegionType::RECTANGLE, {5.0, 5.0, 6.0, 3.0}, 30.0},
    };

    std::vector<std::shared_ptr<casacore::LCRegion>> expected;
    for (const auto& test_case : cases) {
        carta::RegionHandler handler;
        int id(-1);
        ASSERT_TRUE(SetRegion(handler, 0, id, test_case.type, test_case.points, test_case.rotation, reference_csys));
        expected.push_back(handler.GetRegion(id)->GetLCRegion(1, matched_csys, image_shape));
        ASSERT_TRUE(expected.back()) << test_case.name;
    }

    for (int round = 0; round < 30; ++round) {
        carta::RegionHandler region_handler;
        std::vector<std::shared_ptr<carta::Region>> regions;
        for (const auto& test_case : cases) {
            int id(-1);
            ASSERT_TRUE(SetRegion(region_handler, 0, id, test_case.type, test_case.points, test_case.rotation, reference_csys));
            regions.push_back(region_handler.GetRegion(id));
        }

        std::vector<std::shared_ptr<casacore::LCRegion>> lc_regions(regions.size());
        std::vector<std::thread> threads;
        for (size_t i = 0; i < regions.size(); ++i) {
            threads.emplace_back([&, i]() { lc_regions[i] = regions[i]->GetLCRegion(1, matched_csys, image_shape); });
        }
        for (auto& thread : threads) {
            thread.join();
        }

        for (size_t i = 0; i < regions.size(); ++i) {
            ExpectSameLCRegion(lc_regions[i], expected[i], fmt::format("{}: round {}", cases[i].name, round));
            if (::testing::Test::HasFatalFailure()) {
                return;
            }
        }
    }
}
