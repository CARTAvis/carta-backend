/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <casacore/coordinates/Coordinates/DirectionCoordinate.h>
#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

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

    static std::shared_ptr<casacore::CoordinateSystem> TurnedCoordinateSystem(
        double angle, bool mirrored = false, casacore::MDirection::Types frame = casacore::MDirection::J2000) {
        // 101 x 101 image with 1 arcsec pixels, sky axes turned by angle (deg)
        double turn = angle * M_PI / 180.0;
        double increment = M_PI / 180.0 / 3600.0;
        casacore::Matrix<casacore::Double> pc(2, 2);
        pc(0, 0) = cos(turn);
        pc(0, 1) = -sin(turn);
        pc(1, 0) = sin(turn);
        pc(1, 1) = cos(turn);
        auto csys = std::make_shared<casacore::CoordinateSystem>();
        csys->addCoordinate(casacore::DirectionCoordinate(frame, casacore::Projection(casacore::Projection::TAN), 2.0, 0.5,
            mirrored ? increment : -increment, increment, pc, 50.0, 50.0));
        return csys;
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

TEST_F(RegionMatchedTest, TestTurnedImageEllipseCoversSameSky) {
    double bmaj(30.0), bmin(8.0), rotation(20.0);
    auto reference_csys = TurnedCoordinateSystem(0.0);
    RegionState state(0, CARTA::RegionType::ELLIPSE, {Message::Point(50, 50), Message::Point(bmaj, bmin)}, rotation);
    double cos_rotation(cos(rotation * M_PI / 180.0)), sin_rotation(sin(rotation * M_PI / 180.0));

    for (double angle : {0.0, 45.0, 90.0, 180.0}) {
        for (bool mirrored : {false, true}) {
            Region region(state, reference_csys);
            auto csys = TurnedCoordinateSystem(angle, mirrored);
            auto lc_region = region.GetLCRegion(1, csys, casacore::IPosition(2, 101, 101));
            ASSERT_TRUE(lc_region);
            auto mask = lc_region->get();
            auto blc = lc_region->boundingBox().start();

            int wrong_pixels(0);
            for (int x = 0; x < 101; ++x) {
                for (int y = 0; y < 101; ++y) {
                    casacore::Vector<casacore::Double> pixel(2), world, reference_pixel;
                    pixel(0) = x;
                    pixel(1) = y;
                    ASSERT_TRUE(csys->toWorld(world, pixel));
                    ASSERT_TRUE(reference_csys->toPixel(reference_pixel, world));
                    double dx(reference_pixel(0) - 50.0), dy(reference_pixel(1) - 50.0);
                    double along_bmin((dx * cos_rotation) + (dy * sin_rotation)), along_bmaj((dy * cos_rotation) - (dx * sin_rotation));
                    double distance(hypot(along_bmaj / bmaj, along_bmin / bmin));
                    if (fabs(distance - 1.0) < 0.01) {
                        continue; // on the edge
                    }
                    casacore::IPosition mask_pixel(2, x - blc(0), y - blc(1));
                    bool in_box = mask_pixel(0) >= 0 && mask_pixel(1) >= 0 && mask_pixel < mask.shape();
                    bool in_mask = in_box && mask(mask_pixel);
                    wrong_pixels += (in_mask != (distance < 1.0));
                }
            }
            EXPECT_EQ(wrong_pixels, 0) << "turned by " << angle << (mirrored ? " and mirrored" : "");
        }
    }
}

TEST_F(RegionMatchedTest, TestSmallCircleFarFromOrigin) {
    // casacore drops points of an outline that differ by less than 1 in 100000, which is 0.08 pixels at row 8000
    float radius(10.0);
    casacore::IPosition shape(2, 8101, 8101);
    auto reference_csys = TurnedCoordinateSystem(0.0);
    auto other_frame = TurnedCoordinateSystem(0.0, false, casacore::MDirection::ICRS);
    auto stretched = TurnedCoordinateSystem(0.0);
    auto increment = stretched->increment();
    increment[0] *= 2.0;
    ASSERT_TRUE(stretched->setIncrement(increment));

    auto convert = [](const casacore::CoordinateSystem& from, const casacore::CoordinateSystem& to, double x, double y) {
        casacore::Vector<casacore::Double> pixel(2), world, converted;
        pixel(0) = x;
        pixel(1) = y;
        EXPECT_TRUE(from.toWorld(world, pixel));
        EXPECT_TRUE(to.toPixel(converted, world));
        return converted;
    };

    // Near the origin, far from it, and across the left, upper and right edges
    std::vector<std::pair<float, float>> centers{
        {50.3, 100.2}, {50.3, 8000.2}, {8000.3, 8000.2}, {0.3, 8000.2}, {50.3, 8100.2}, {8100.3, 50.2}};
    for (auto& csys : {other_frame, stretched}) {
        for (auto [center_x, center_y] : centers) {
            RegionState state(0, CARTA::RegionType::ELLIPSE, {Message::Point(center_x, center_y), Message::Point(radius, radius)}, 0.0);
            Region region(state, reference_csys);
            auto lc_region = region.GetLCRegion(1, csys, shape);
            ASSERT_TRUE(lc_region);
            EXPECT_EQ(lc_region->latticeShape(), shape);
            auto mask = lc_region->get();
            auto blc = lc_region->boundingBox().start();

            auto center = convert(*reference_csys, *csys, center_x, center_y);
            int first_x(floor(center(0)) - 15), first_y(floor(center(1)) - 15), wrong_pixels(0);
            for (int x = std::max(first_x, 0); x < std::min(first_x + 32, 8101); ++x) {
                for (int y = std::max(first_y, 0); y < std::min(first_y + 32, 8101); ++y) {
                    auto pixel = convert(*csys, *reference_csys, x, y);
                    double distance(hypot(pixel(0) - center_x, pixel(1) - center_y));
                    if (fabs(distance - radius) < 0.05) {
                        continue; // on the edge
                    }
                    casacore::IPosition mask_pixel(2, x - blc(0), y - blc(1));
                    bool in_box = mask_pixel(0) >= 0 && mask_pixel(1) >= 0 && mask_pixel < mask.shape();
                    bool in_mask = in_box && mask(mask_pixel);
                    wrong_pixels += (in_mask != (distance < radius));
                }
            }
            EXPECT_EQ(wrong_pixels, 0) << "center " << center_x << ", " << center_y << (csys == stretched ? ", stretched" : ", ICRS");
        }
    }
}

TEST_F(RegionMatchedTest, TestEllipseAngleOnAllSkyMap) {
    auto degree_map = [](casacore::Projection::Type projection, double longitude, double latitude) {
        casacore::Matrix<casacore::Double> pc(2, 2, 0.0);
        pc.diagonal() = 1.0;
        double degree = M_PI / 180.0;
        auto csys = std::make_shared<casacore::CoordinateSystem>();
        csys->addCoordinate(casacore::DirectionCoordinate(casacore::MDirection::GALACTIC, casacore::Projection(projection),
            longitude * degree, latitude * degree, -degree, degree, pc, 180.0, 90.0));
        return csys;
    };
    auto expect_same_angle = [](std::shared_ptr<casacore::CoordinateSystem> reference, std::shared_ptr<casacore::CoordinateSystem> matched,
                                 float x, float rotation) {
        Region region(RegionState(0, CARTA::RegionType::ELLIPSE, {Message::Point(x, 90), Message::Point(20, 5)}, rotation), reference);
        auto record = region.GetImageRegionRecord(1, matched, casacore::IPosition(2, 360, 180));
        ASSERT_FALSE(record.empty());
        double difference = remainder(record.asDouble("theta") - ((rotation + 90.0) * M_PI / 180.0), M_PI);
        EXPECT_NEAR(difference, 0.0, 1e-3) << "at " << x;
    };

    // One end of the ellipse is on the other side of the matched map
    for (float x : {178.0, 181.0}) {
        expect_same_angle(degree_map(casacore::Projection::CAR, 180.0, 0.0), degree_map(casacore::Projection::CAR, 0.0, 0.0), x, 30.0);
    }
    // A long horizontal axis is curved on the matched map
    expect_same_angle(degree_map(casacore::Projection::TAN, 0.0, 60.0), degree_map(casacore::Projection::CAR, 0.0, 0.0), 180.0, 90.0);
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

TEST_F(RegionMatchedTest, TestMatchedImagePolygonWithManyEvenSides) {
    auto image_path = FitsImages() / "noise_10px_10px.fits";
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
    auto csys = frame->CoordinateSystem();
    auto image_shape = frame->ImageShape();

    // Sides of 0.2 pixels, which the approximation for matched images divides into two
    int num_corners(125);
    std::vector<float> points;
    for (int i = 0; i < num_corners; ++i) {
        double angle = 2.0 * M_PI * i / num_corners;
        points.push_back(4.7 + (3.9 * cos(angle)));
        points.push_back(4.6 + (3.9 * sin(angle)));
    }

    int file_id(0), region_id(-1);
    carta::RegionHandler region_handler;
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::POLYGON, points, 0.0, csys));
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region);

    // The matched image is the same image, so the region has the same pixels
    auto lc_region = region->GetLCRegion(file_id, csys, image_shape);
    auto matched_lc_region = region->GetLCRegion(file_id + 1, csys, image_shape);
    ASSERT_TRUE(lc_region);
    ASSERT_TRUE(matched_lc_region);
    ASSERT_EQ(matched_lc_region->boundingBox().start(), lc_region->boundingBox().start());
    ASSERT_EQ(matched_lc_region->shape(), lc_region->shape());
    EXPECT_EQ(matched_lc_region->get().tovector(), lc_region->get().tovector());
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

TEST_F(RegionMatchedTest, TestEllipseRecordInOtherSkyFrame) {
    // casacore does not convert an ellipse to another sky frame, but J2000 and ICRS are nearly the same
    auto reference_csys = TurnedCoordinateSystem(0.0);
    casacore::IPosition shape(2, 101, 101);

    for (auto axes : {Message::Point(10, 30), Message::Point(30, 10)}) {
        for (double angle : {0.0, 45.0}) {
            Region region(RegionState(0, CARTA::RegionType::ELLIPSE, {Message::Point(50, 50), axes}, 20.0), reference_csys);
            auto same_frame = region.GetImageRegionRecord(1, TurnedCoordinateSystem(angle), shape);
            auto other_frame = region.GetImageRegionRecord(2, TurnedCoordinateSystem(angle, false, casacore::MDirection::ICRS), shape);
            ASSERT_FALSE(same_frame.empty());
            ASSERT_FALSE(other_frame.empty());

            auto radii = other_frame.asArrayFloat("radii").tovector();
            EXPECT_NEAR(radii[0], 30.0, 1e-3);
            EXPECT_NEAR(radii[1], 10.0, 1e-3);
            double difference = remainder(other_frame.asDouble("theta") - same_frame.asDouble("theta"), M_PI);
            EXPECT_NEAR(difference, 0.0, 1e-3) << "radii " << axes.x() << ", " << axes.y() << ", image turned by " << angle;
        }
    }
}

TEST_F(RegionMatchedTest, TestPolygonRecordInOtherSkyFrame) {
    // The exporter leaves out the last point, which must be the repeated first point and not a corner
    std::vector<CARTA::Point> corners{Message::Point(20, 20), Message::Point(60, 20), Message::Point(60, 50), Message::Point(20, 50)};
    auto csys = TurnedCoordinateSystem(0.0, false, casacore::MDirection::ICRS);

    for (auto type : {CARTA::RegionType::POLYGON, CARTA::RegionType::ANNPOLYGON}) {
        Region region(RegionState(0, type, corners, 0.0), TurnedCoordinateSystem(0.0));
        auto record = region.GetImageRegionRecord(1, csys, casacore::IPosition(2, 101, 101));
        ASSERT_FALSE(record.empty());
        auto x = record.asArrayFloat("x").tovector();
        auto y = record.asArrayFloat("y").tovector();
        ASSERT_EQ(x.size(), corners.size() + 1) << "type " << type;
        ASSERT_EQ(y.size(), corners.size() + 1) << "type " << type;
        EXPECT_EQ(x.back(), x.front());
        EXPECT_EQ(y.back(), y.front());
    }
}

TEST_F(RegionMatchedTest, TestNoRecordForRegionOutsideSky) {
    // The sky is a disk with a radius of 57.3 pixels, so the corners have no world coordinates
    casacore::Matrix<casacore::Double> pc(2, 2, 0.0);
    pc.diagonal() = 1.0;
    double increment = M_PI / 180.0;
    auto csys = std::make_shared<casacore::CoordinateSystem>();
    csys->addCoordinate(casacore::DirectionCoordinate(
        casacore::MDirection::J2000, casacore::Projection(casacore::Projection::SIN), 0.0, 0.0, -increment, increment, pc, 50.0, 50.0));

    for (auto type : {CARTA::RegionType::POINT, CARTA::RegionType::ELLIPSE, CARTA::RegionType::ANNCOMPASS}) {
        for (float center : {50.0, 2.0}) {
            std::vector<CARTA::Point> points{Message::Point(center, center)};
            if (type != CARTA::RegionType::POINT) {
                points.push_back(Message::Point(5, 5));
            }
            Region region(RegionState(0, type, points, 0.0), csys);
            auto record = region.GetImageRegionRecord(1, csys, casacore::IPosition(2, 101, 101));
            EXPECT_EQ(record.empty(), center == 2.0) << "type " << type << " at " << center;
        }
    }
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
