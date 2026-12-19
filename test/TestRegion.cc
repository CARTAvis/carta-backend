/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>
#include <set>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Region/Region.h"
#include "Region/RegionHandler.h"
#include "src/Frame/Frame.h"

using namespace carta;

TEST(AnnulusMaskTest, RectangularPixelsPreserveMatchedGeometry) {
    auto csys = std::make_shared<casacore::CoordinateSystem>(casacore::CoordinateUtil::defaultCoords2D());
    auto increments = csys->increment();
    increments(0) *= 2;
    ASSERT_TRUE(csys->setIncrement(increments));
    const casacore::IPosition shape(2, 40, 40);
    for (const auto axes : {Message::Point(3, 6), Message::Point(6, 3), Message::Point(4, 4)}) {
        for (float rotation : {0.0f, 30.0f, 90.0f, 270.0f}) {
            Region region(
                RegionState(0, CARTA::ANNULUS, {Message::Point(20.25, 20.25), axes, Message::Point(axes.x() / 3, axes.y() / 3)}, rotation),
                csys);
            std::set<std::pair<int, int>> reference_pixels;
            for (int file_id : {0, 1}) {
                if (file_id == 1) {
                    // Export can populate the analytic conversion cache before a measurement requests its mask.
                    region.GetImageRegionRecord(file_id, csys, shape);
                }
                auto lc = region.GetLCRegion(file_id, csys, shape);
                ASSERT_TRUE(lc);
                auto mask = region.GetImageRegionMask(file_id);
                ASSERT_EQ(mask.ndim(), 2);
                auto start = lc->boundingBox().start();
                std::set<std::pair<int, int>> pixels;
                for (int y = 0; y < mask.shape()(1); ++y) {
                    for (int x = 0; x < mask.shape()(0); ++x) {
                        if (mask.getAt(casacore::IPosition(2, x, y)))
                            pixels.emplace(x + start(0), y + start(1));
                    }
                }
                if (file_id == 0)
                    reference_pixels = pixels;
                else
                    EXPECT_EQ(pixels, reference_pixels) << "rotation=" << rotation << " axes=" << axes.x() << ',' << axes.y();
            }
        }
    }
}

TEST(AnnulusMaskTest, MatchedRotationPreservesSelectedPixels) {
    auto source = std::make_shared<casacore::CoordinateSystem>(casacore::CoordinateUtil::defaultCoords2D());
    auto target = std::make_shared<casacore::CoordinateSystem>(*source);
    auto reference = source->referencePixel();
    reference(0) = reference(1) = 20;
    ASSERT_TRUE(source->setReferencePixel(reference));
    ASSERT_TRUE(target->setReferencePixel(reference));
    casacore::Matrix<casacore::Double> rotation(2, 2, 0.0);
    rotation(0, 1) = -1;
    rotation(1, 0) = 1;
    ASSERT_TRUE(target->setLinearTransform(rotation));

    const casacore::IPosition shape(2, 40, 40);
    Region region(RegionState(0, CARTA::ANNULUS, {Message::Point(20, 20), Message::Point(3, 7), Message::Point(1.5, 3.5)}, 30), source);
    std::set<std::pair<int, int>> source_pixels, target_pixels;
    for (int file_id : {0, 1}) {
        auto lc = region.GetLCRegion(file_id, file_id == 0 ? source : target, shape);
        ASSERT_TRUE(lc);
        auto mask = region.GetImageRegionMask(file_id);
        const auto start = lc->boundingBox().start();
        for (int y = 0; y < mask.shape()(1); ++y) {
            for (int x = 0; x < mask.shape()(0); ++x) {
                if (mask.getAt(casacore::IPosition(2, x, y))) {
                    const int px = x + start(0), py = y + start(1);
                    if (file_id == 0) {
                        source_pixels.emplace(py, 40 - px);
                    } else {
                        target_pixels.emplace(px, py);
                    }
                }
            }
        }
    }
    EXPECT_EQ(target_pixels, source_pixels);
}

TEST(AnnulusMaskTest, ReferenceAndMatchedMasksExcludeTheHole) {
    auto csys = std::make_shared<casacore::CoordinateSystem>(casacore::CoordinateUtil::defaultCoords3D());
    const casacore::IPosition shape(3, 20, 20, 10);
    Region region(RegionState(0, CARTA::ANNULUS, {Message::Point(10, 10), Message::Point(4, 4), Message::Point(2, 2)}, 0), csys);
    for (int file_id : {0, 1}) {
        auto lc = region.GetLCRegion(file_id, csys, shape);
        ASSERT_TRUE(lc);
        auto mask = region.GetImageRegionMask(file_id);
        ASSERT_EQ(mask.ndim(), 2);
        const auto start = lc->boundingBox().start();
        int selected = 0;
        for (int y = 0; y < mask.shape()(1); ++y) {
            for (int x = 0; x < mask.shape()(0); ++x) {
                const int dx = x + start(0) - 10, dy = y + start(1) - 10;
                const int radius_squared = dx * dx + dy * dy;
                const bool expected = radius_squared <= 16 && radius_squared > 4;
                EXPECT_EQ(mask.getAt(casacore::IPosition(2, x, y)), expected);
                selected += expected;
            }
        }
        EXPECT_EQ(selected, 36);
    }
}

TEST(AnnulusMaskTest, NonOverlappingHoleAndOuterEllipse) {
    auto csys = std::make_shared<casacore::CoordinateSystem>(casacore::CoordinateUtil::defaultCoords2D());
    const casacore::IPosition shape(2, 20, 20);
    Region partial(RegionState(0, CARTA::ANNULUS, {Message::Point(-3, 10), Message::Point(4, 4), Message::Point(2, 2)}, 0), csys);
    ASSERT_TRUE(partial.GetLCRegion(0, csys, shape));
    Region outside(RegionState(0, CARTA::ANNULUS, {Message::Point(100, 100), Message::Point(4, 4), Message::Point(2, 2)}, 0), csys);
    EXPECT_FALSE(outside.GetLCRegion(0, csys, shape));
}

namespace {
std::set<std::pair<int, int>> MaskPixels(
    Region& region, int file_id, std::shared_ptr<casacore::CoordinateSystem> csys, const casacore::IPosition& shape) {
    std::set<std::pair<int, int>> pixels;
    auto lc = region.GetLCRegion(file_id, csys, shape);
    if (!lc) {
        return pixels;
    }
    auto mask = region.GetImageRegionMask(file_id);
    const auto start = lc->boundingBox().start();
    for (int y = 0; y < mask.shape()(1); ++y) {
        for (int x = 0; x < mask.shape()(0); ++x) {
            if (mask.getAt(casacore::IPosition(2, x, y))) {
                pixels.emplace(x + start(0), y + start(1));
            }
        }
    }
    return pixels;
}
} // namespace

// Casacore refuses an empty hole, so a hole that holds no pixel centre must leave the outer ellipse.
TEST(AnnulusMaskTest, HoleWithoutPixelCentreSelectsTheOuterEllipse) {
    auto csys = std::make_shared<casacore::CoordinateSystem>(casacore::CoordinateUtil::defaultCoords2D());
    struct Case {
        CARTA::Point center, outer, inner;
        float rotation;
        casacore::IPosition shape;
        size_t pixels;
    };
    const std::vector<Case> cases{
        {Message::Point(10.5, 10.5), Message::Point(2, 2), Message::Point(0.25, 0.25), 0, casacore::IPosition(2, 20, 20), 12},
        {Message::Point(-10, -10), Message::Point(90, 15), Message::Point(30, 5), 45, casacore::IPosition(2, 100, 100), 3}};
    for (const auto& c : cases) {
        SCOPED_TRACE(c.center.x());
        Region annulus(RegionState(0, CARTA::ANNULUS, {c.center, c.outer, c.inner}, c.rotation), csys);
        Region outer(RegionState(0, CARTA::ELLIPSE, {c.center, c.outer}, c.rotation), csys);
        const auto selected = MaskPixels(annulus, 0, csys, c.shape);
        EXPECT_EQ(selected.size(), c.pixels);
        EXPECT_EQ(selected, MaskPixels(outer, 0, csys, c.shape));
    }
}

TEST(AnnulusMaskTest, MatchedHoleWithoutPixelCentreSelectsTheOuterEllipse) {
    auto source = std::make_shared<casacore::CoordinateSystem>(casacore::CoordinateUtil::defaultCoords2D());
    auto reference = source->referencePixel();
    reference(0) = reference(1) = 10;
    ASSERT_TRUE(source->setReferencePixel(reference));
    auto shifted = std::make_shared<casacore::CoordinateSystem>(*source);
    // The hole moves to (11.2, 10.7), still 0.36 pixels from the nearest pixel centre.
    reference(0) = 10.7;
    reference(1) = 10.2;
    ASSERT_TRUE(shifted->setReferencePixel(reference));
    auto rotated = std::make_shared<casacore::CoordinateSystem>(*source);
    casacore::Matrix<casacore::Double> rotation(2, 2, 0.0);
    rotation(0, 1) = -1;
    rotation(1, 0) = 1;
    ASSERT_TRUE(rotated->setLinearTransform(rotation));

    const casacore::IPosition shape(2, 20, 20);
    Region annulus(
        RegionState(0, CARTA::ANNULUS, {Message::Point(10.5, 10.5), Message::Point(2, 2), Message::Point(0.25, 0.25)}, 0), source);
    Region outer(RegionState(0, CARTA::ELLIPSE, {Message::Point(10.5, 10.5), Message::Point(2, 2)}, 0), source);
    int file_id = 1;
    for (const auto& target : {source, shifted, rotated}) {
        SCOPED_TRACE(file_id);
        const auto selected = MaskPixels(annulus, file_id, target, shape);
        EXPECT_FALSE(selected.empty());
        EXPECT_EQ(selected, MaskPixels(outer, file_id, target, shape));
        ++file_id;
    }
}

// The export record of an annulus has one form on any image: its outer and inner ellipse in "regions".
TEST(AnnulusMaskTest, ExportRecordHasTheSameFormOnAMatchedImage) {
    auto source = std::make_shared<casacore::CoordinateSystem>(casacore::CoordinateUtil::defaultCoords2D());
    auto shifted = std::make_shared<casacore::CoordinateSystem>(*source);
    auto reference = shifted->referencePixel();
    reference(0) += 0.7;
    ASSERT_TRUE(shifted->setReferencePixel(reference));
    const casacore::IPosition shape(2, 20, 20);
    Region annulus(RegionState(0, CARTA::ANNULUS, {Message::Point(10, 10), Message::Point(4, 2), Message::Point(2, 1)}, 30), source);
    int file_id = 0;
    for (const auto& target : {source, shifted}) {
        SCOPED_TRACE(file_id);
        const auto record = annulus.GetImageRegionRecord(file_id, target, shape);
        ASSERT_TRUE(record.isDefined("regions"));
        EXPECT_FALSE(record.isDefined("region1"));
        const auto& regions = record.asRecord("regions");
        EXPECT_EQ(regions.asInt("nr"), 2);
        EXPECT_EQ(regions.asRecord(0).asString("name"), "LCEllipsoid");
        EXPECT_EQ(regions.asRecord(1).asString("name"), "LCEllipsoid");
        ++file_id;
    }
}

TEST(AnnulusMaskTest, ThinAnnulusWithIdenticalOuterAndInnerPixelsIsEmpty) {
    auto csys = std::make_shared<casacore::CoordinateSystem>(casacore::CoordinateUtil::defaultCoords2D());
    const casacore::IPosition shape(2, 20, 20);
    Region annulus(RegionState(0, CARTA::ANNULUS, {Message::Point(10, 10), Message::Point(0.9, 0.9), Message::Point(0.5, 0.5)}, 0), csys);
    EXPECT_TRUE(MaskPixels(annulus, 0, csys, shape).empty());
    EXPECT_TRUE(MaskPixels(annulus, 1, csys, shape).empty());
}

class RegionTest : public ::testing::Test {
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

TEST_F(RegionTest, TestSetUpdateRemoveRegion) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::RECTANGLE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    // RegionHandler checks
    ASSERT_TRUE(ok);
    ASSERT_FALSE(region_handler.IsPointRegion(region_id));
    ASSERT_FALSE(region_handler.IsLineRegion(region_id));
    ASSERT_TRUE(region_handler.IsClosedRegion(region_id));

    // Region checks
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    ASSERT_TRUE(region->IsValid());
    ASSERT_FALSE(region->IsPoint());
    ASSERT_FALSE(region->IsLineType());
    ASSERT_FALSE(region->IsAnnotation());
    ASSERT_FALSE(region->RegionChanged());
    ASSERT_TRUE(region->IsConnected());
    ASSERT_EQ(region->CoordinateSystem(), csys);
    auto region_state = region->GetRegionState();
    ASSERT_FALSE(region_state.IsRotbox());

    // Update region
    rotation = 30.0;
    ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    ASSERT_TRUE(region->IsValid());
    ASSERT_TRUE(region->RegionChanged());
    auto new_region_state = region->GetRegionState();
    ASSERT_FALSE(region_state == new_region_state);
    ASSERT_TRUE(new_region_state.IsRotbox());

    // Remove region and frame (not set, should not cause error)
    region_handler.RemoveRegion(region_id);
    auto no_region = region_handler.GetRegion(region_id);
    ASSERT_FALSE(no_region);
}

TEST_F(RegionTest, TestReferenceImageRectangleLCRegion) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::RECTANGLE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    // Get Region as 3D LCRegion
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    auto image_shape = frame->ImageShape();
    auto lc_region = region->GetLCRegion(file_id, csys, image_shape);
    ASSERT_TRUE(lc_region); // shared_ptr<casacore::LCRegion>
    ASSERT_EQ(lc_region->ndim(), 2);
    ASSERT_EQ(lc_region->latticeShape()(0), image_shape(0));
    ASSERT_EQ(lc_region->latticeShape()(1), image_shape(1));
    ASSERT_EQ(lc_region->shape(), casacore::IPosition(2, 5, 3));
}

TEST_F(RegionTest, TestReferenceImageRotboxLCRegion) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::RECTANGLE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(30.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);

    // Get Region as 3D LCRegion
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    auto image_shape = frame->ImageShape();
    auto lc_region = region->GetLCRegion(file_id, csys, image_shape);
    ASSERT_TRUE(lc_region); // shared_ptr<casacore::LCRegion>
    ASSERT_EQ(lc_region->ndim(), 2);
    ASSERT_EQ(lc_region->latticeShape()(0), image_shape(0));
    ASSERT_EQ(lc_region->latticeShape()(1), image_shape(1));
    ASSERT_EQ(lc_region->shape(), casacore::IPosition(2, 5, 5));
}

TEST_F(RegionTest, TestReferenceImageEllipseLCRegion) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::ELLIPSE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);

    // Get Region as 3D LCRegion
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    auto image_shape = frame->ImageShape();
    auto lc_region = region->GetLCRegion(file_id, csys, image_shape);
    ASSERT_TRUE(lc_region); // shared_ptr<casacore::LCRegion>
    ASSERT_EQ(lc_region->ndim(), 2);
    ASSERT_EQ(lc_region->latticeShape()(0), image_shape(0));
    ASSERT_EQ(lc_region->latticeShape()(1), image_shape(1));
    ASSERT_EQ(lc_region->shape(), casacore::IPosition(2, 7, 9));
}

TEST_F(RegionTest, TestReferenceImagePolygonLCRegion) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::POLYGON;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0, 1.0, 6.0, 3.0, 8.0};
    float rotation(0.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);

    // Get Region as 3D LCRegion
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    auto image_shape = frame->ImageShape();
    auto lc_region = region->GetLCRegion(file_id, csys, image_shape);
    ASSERT_TRUE(lc_region); // shared_ptr<casacore::LCRegion>
    ASSERT_EQ(lc_region->ndim(), 2);
    ASSERT_EQ(lc_region->latticeShape()(0), image_shape(0));
    ASSERT_EQ(lc_region->latticeShape()(1), image_shape(1));
    ASSERT_EQ(lc_region->shape(), casacore::IPosition(2, 5, 6));
}

TEST_F(RegionTest, TestReferenceImagePointRecord) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::POINT;
    std::vector<float> points = {4.0, 2.0};
    float rotation(0.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);

    // Get Region as casacore::Record
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    auto image_shape = frame->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "LCBox");
    ASSERT_FALSE(region_record.asBool("oneRel"));
    auto blc = region_record.asArrayFloat("blc").tovector();
    auto trc = region_record.asArrayFloat("trc").tovector();
    ASSERT_EQ(blc.size(), 3);
    ASSERT_EQ(trc.size(), 3);
    ASSERT_FLOAT_EQ(blc[0], points[0]);
    ASSERT_FLOAT_EQ(blc[1], points[1]);
    ASSERT_FLOAT_EQ(blc[2], 0.0); // min channel
    ASSERT_FLOAT_EQ(trc[0], points[0]);
    ASSERT_FLOAT_EQ(trc[1], points[1]);
    ASSERT_FLOAT_EQ(trc[2], 9.0); // max channel
}

TEST_F(RegionTest, TestReferenceImageLineRecord) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::LINE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);

    // Get Region as casacore::Record (from control points, no casacore Line region)
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    auto image_shape = frame->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "line");
    ASSERT_FALSE(region_record.asBool("oneRel"));
    auto x = region_record.asArrayFloat("x").tovector();
    auto y = region_record.asArrayFloat("y").tovector();
    ASSERT_EQ(x.size(), 2);
    ASSERT_EQ(y.size(), 2);
    ASSERT_FLOAT_EQ(x[0], points[0]);
    ASSERT_FLOAT_EQ(x[1], points[2]);
    ASSERT_FLOAT_EQ(y[0], points[1]);
    ASSERT_FLOAT_EQ(y[1], points[3]);
}

TEST_F(RegionTest, TestReferenceImageRectangleRecord) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::RECTANGLE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);

    // Get Region as casacore::Record
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    auto image_shape = frame->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "LCPolygon"); // box corners set as polygon
    ASSERT_FALSE(region_record.asBool("oneRel"));
    // x, y order is [blc, brc, trc, tlc, blc]
    auto x = region_record.asArrayDouble("x").tovector();
    auto y = region_record.asArrayDouble("y").tovector();
    float left_x = points[0] - (points[2] / 2.0);
    float right_x = points[0] + (points[2] / 2.0);
    float bottom_y = points[1] - (points[3] / 2.0);
    float top_y = points[1] + (points[3] / 2.0);
    ASSERT_EQ(x.size(), 5); // casacore repeats first point to close polygon
    ASSERT_EQ(y.size(), 5); // casacore repeats first point to close polygon
    ASSERT_FLOAT_EQ(x[0], left_x);
    ASSERT_FLOAT_EQ(x[1], right_x);
    ASSERT_FLOAT_EQ(x[2], right_x);
    ASSERT_FLOAT_EQ(x[3], left_x);
    ASSERT_FLOAT_EQ(x[4], left_x);
    ASSERT_FLOAT_EQ(y[0], bottom_y);
    ASSERT_FLOAT_EQ(y[1], bottom_y);
    ASSERT_FLOAT_EQ(y[2], top_y);
    ASSERT_FLOAT_EQ(y[3], top_y);
    ASSERT_FLOAT_EQ(y[4], bottom_y);
}

TEST_F(RegionTest, TestReferenceImageRotboxRecord) {
    // Record is for unrotated rectangle; RegionState used for angle in export
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::RECTANGLE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(30.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);

    // Get Region as casacore::Record
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    auto image_shape = frame->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "LCPolygon"); // box corners set as polygon
    ASSERT_FALSE(region_record.asBool("oneRel"));
    // x, y order is [blc, brc, trc, tlc, blc]
    auto x = region_record.asArrayDouble("x").tovector();
    auto y = region_record.asArrayDouble("y").tovector();
    float left_x = points[0] - (points[2] / 2.0);
    float right_x = points[0] + (points[2] / 2.0);
    float bottom_y = points[1] - (points[3] / 2.0);
    float top_y = points[1] + (points[3] / 2.0);
    ASSERT_EQ(x.size(), 5); // repeats first point to close polygon
    ASSERT_EQ(y.size(), 5); // repeats first point to close polygon
    ASSERT_FLOAT_EQ(x[0], left_x);
    ASSERT_FLOAT_EQ(x[1], right_x);
    ASSERT_FLOAT_EQ(x[2], right_x);
    ASSERT_FLOAT_EQ(x[3], left_x);
    ASSERT_FLOAT_EQ(x[4], left_x);
    ASSERT_FLOAT_EQ(y[0], bottom_y);
    ASSERT_FLOAT_EQ(y[1], bottom_y);
    ASSERT_FLOAT_EQ(y[2], top_y);
    ASSERT_FLOAT_EQ(y[3], top_y);
    ASSERT_FLOAT_EQ(y[4], bottom_y);
}

TEST_F(RegionTest, TestReferenceImageEllipseRecord) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::ELLIPSE;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0};
    float rotation(0.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);

    // Get Region as casacore::Record
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    auto image_shape = frame->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "LCEllipsoid");
    ASSERT_FALSE(region_record.asBool("oneRel"));
    auto center = region_record.asArrayFloat("center").tovector();
    ASSERT_FLOAT_EQ(center[0], points[0]);
    ASSERT_FLOAT_EQ(center[1], points[1]);
    auto radii = region_record.asArrayFloat("radii").tovector();
    ASSERT_FLOAT_EQ(radii[0], points[2]);
    ASSERT_FLOAT_EQ(radii[1], points[3]);
}

TEST_F(RegionTest, TestReferenceImagePolygonRecord) {
    auto image_path = FitsImages() / "noise_3d.fits";
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set region
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    CARTA::RegionType region_type = CARTA::RegionType::POLYGON;
    std::vector<float> points = {5.0, 5.0, 4.0, 3.0, 1.0, 6.0, 3.0, 8.0}; // 4 points
    float rotation(0.0);
    auto csys = frame->CoordinateSystem();
    bool ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);

    // Get Region as casacore::Record
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region); // shared_ptr<Region>
    auto image_shape = frame->ImageShape();
    auto region_record = region->GetImageRegionRecord(file_id, csys, image_shape);
    ASSERT_GT(region_record.nfields(), 0);
    ASSERT_EQ(region_record.asInt("isRegion"), 1);
    ASSERT_EQ(region_record.asString("name"), "LCPolygon");
    ASSERT_FALSE(region_record.asBool("oneRel"));
    // x, y points
    auto x = region_record.asArrayFloat("x").tovector();
    auto y = region_record.asArrayFloat("y").tovector();
    ASSERT_EQ(x.size(), 5); // casacore repeats first point to close polygon
    ASSERT_EQ(y.size(), 5); // casacore repeats first point to close polygon
    ASSERT_FLOAT_EQ(x[0], points[0]);
    ASSERT_FLOAT_EQ(x[1], points[2]);
    ASSERT_FLOAT_EQ(x[2], points[4]);
    ASSERT_FLOAT_EQ(x[3], points[6]);
    ASSERT_FLOAT_EQ(y[0], points[1]);
    ASSERT_FLOAT_EQ(y[1], points[3]);
    ASSERT_FLOAT_EQ(y[2], points[5]);
    ASSERT_FLOAT_EQ(y[3], points[7]);
}
