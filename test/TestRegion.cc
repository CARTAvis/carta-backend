/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <numeric>
#include <set>
#include <thread>

#include <hdf5.h>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "Region/Region.h"
#include "Region/RegionHandler.h"
#include "src/Frame/Frame.h"

using namespace carta;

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
    ASSERT_TRUE(region->IsConnected());
    ASSERT_EQ(region->CoordinateSystem(), csys);
    auto region_state = region->GetRegionState();
    ASSERT_FALSE(region_state.IsRotbox());

    // Update region
    rotation = 30.0;
    ok = SetRegion(region_handler, file_id, region_id, region_type, points, rotation, csys);
    ASSERT_TRUE(ok);
    ASSERT_TRUE(region->IsValid());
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

TEST_F(RegionTest, ConcurrentLCRegionWhileRegionChanges) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
    auto csys = frame->CoordinateSystem();
    auto image_shape = frame->ImageShape();
    int file_id(0);

    // Rectangles centered at (5, 5), inside image
    auto region_state = [&](float width) {
        return RegionState(file_id, CARTA::RegionType::RECTANGLE, {Message::Point(5, 5), Message::Point(width, 3)}, 0.0);
    };
    carta::Region region(region_state(4), csys);

    constexpr int num_threads = 4;
    for (int i = 0; i < 500; ++i) {
        std::atomic<int> num_ready(0);
        std::atomic<int> num_null(0);
        std::vector<std::thread> threads;
        for (int j = 0; j < num_threads; ++j) {
            threads.emplace_back([&]() {
                ++num_ready;
                while (num_ready < num_threads) {
                    std::this_thread::yield();
                }
                if (!region.GetLCRegion(file_id, csys, image_shape)) {
                    ++num_null;
                }
            });
        }

        // Change region while threads get the LCRegion
        while (num_ready < num_threads) {
            std::this_thread::yield();
        }
        float width = (i % 2 == 0) ? 2 : 4;
        bool updated = region.UpdateRegion(region_state(width));
        for (auto& thread : threads) {
            thread.join();
        }
        ASSERT_TRUE(updated);
        ASSERT_EQ(num_null, 0); // region is always inside image

        // LCRegion for the previous region must not be cached
        auto lc_region = region.GetLCRegion(file_id, csys, image_shape);
        ASSERT_TRUE(lc_region);
        ASSERT_EQ(lc_region->shape()(0), width + 1);

        // Reset cache, so the next iteration creates the LCRegion
        ASSERT_TRUE(region.UpdateRegion(region_state(6)));
    }
}

TEST_F(RegionTest, UpdateRegionReportsWhetherRegionChanged) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    auto region_state = [](float width, float rotation = 0.0) {
        return RegionState(0, CARTA::RegionType::RECTANGLE, {Message::Point(5, 5), Message::Point(width, 3)}, rotation);
    };
    carta::Region region(region_state(4), csys);
    ASSERT_TRUE(region.IsValid());

    bool changed(true);
    ASSERT_TRUE(region.UpdateRegion(region_state(4), &changed)); // same state
    ASSERT_FALSE(changed);
    ASSERT_TRUE(region.UpdateRegion(region_state(6), &changed)); // new size
    ASSERT_TRUE(changed);
    ASSERT_TRUE(region.UpdateRegion(region_state(6, 30.0), &changed)); // new rotation
    ASSERT_TRUE(changed);
    auto ellipse_state = region_state(6, 30.0);
    ellipse_state.type = CARTA::RegionType::ELLIPSE;
    ASSERT_TRUE(region.UpdateRegion(ellipse_state, &changed)); // new type, same points and rotation
    ASSERT_TRUE(changed);
    ASSERT_TRUE(region.UpdateRegion(region_state(6, 30.0), &changed)); // back to rectangle
    ASSERT_TRUE(changed);
    auto moved_ref_state = region_state(6, 30.0);
    moved_ref_state.reference_file_id = 1;
    ASSERT_FALSE(region.UpdateRegion(moved_ref_state, &changed)); // changing reference file without csys is rejected
    ASSERT_FALSE(changed);
    ASSERT_EQ(region.GetRegionState().reference_file_id, 0);
    ASSERT_TRUE(region.UpdateRegion(moved_ref_state, &changed, csys)); // new reference file id
    ASSERT_TRUE(changed);
    ASSERT_TRUE(region.UpdateRegion(region_state(6, 30.0), &changed, csys)); // back to reference file id 0
    ASSERT_TRUE(changed);

    // An invalid state (width not positive) is rejected: the old state is kept, and nothing changed
    ASSERT_FALSE(region.UpdateRegion(region_state(-1), &changed));
    ASSERT_FALSE(changed);
    ASSERT_TRUE(region.IsValid());
    ASSERT_TRUE(region.GetRegionState() == region_state(6, 30.0));

    // The result is optional
    ASSERT_TRUE(region.UpdateRegion(region_state(2)));
    ASSERT_TRUE(region.GetRegionState() == region_state(2));
}

TEST_F(RegionTest, SetRegionReportsRejectedUpdate) {
    // An update with an invalid state is rejected and the region keeps its state. SetRegion must report the failure, so
    // the client gets a failed SET_REGION_ACK and no region data are sent again.
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, 4.0, 3.0}, 0.0, csys));
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region);
    auto state = region->GetRegionState();

    // Width not positive, a NaN point, and wrong point count
    ASSERT_FALSE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, -1.0, 3.0}, 0.0, csys));
    ASSERT_FALSE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, {NAN, 5.0, 4.0, 3.0}, 0.0, csys));
    ASSERT_FALSE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0}, 0.0, csys));
    ASSERT_TRUE(region->GetRegionState() == state);
    ASSERT_TRUE(region_handler.GetRegion(region_id)); // region is kept

    // An unchanged valid update succeeds and keeps the state
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, 4.0, 3.0}, 0.0, csys));
    ASSERT_TRUE(region->GetRegionState() == state);

    // A valid update that changes the region still succeeds
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, 6.0, 3.0}, 0.0, csys));
    ASSERT_FALSE(region->GetRegionState() == state);
}

TEST_F(RegionTest, SetRegionUpdateCacheAndSpectralRequirements) {
    // A rejected or unchanged update keeps the LCRegion cache and the spectral requirement state; a changing update clears the
    // caches and marks the spectral requirements as new.
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    auto image_shape = frame->ImageShape();
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, 4.0, 3.0}, 0.0, csys));
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region);

    CARTA::SetStatsRequirements_StatsConfig stats_config;
    stats_config.set_coordinate("z");
    stats_config.add_stats_types(CARTA::StatsType::NumPixels);
    ASSERT_TRUE(region_handler.SetStatsRequirements(region_id, file_id, frame, {stats_config}));

    CARTA::HistogramConfig histogram_config;
    histogram_config.set_coordinate("z");
    histogram_config.set_channel(CURRENT_Z);
    histogram_config.set_num_bins(2);
    ASSERT_TRUE(region_handler.SetHistogramRequirements(region_id, file_id, frame, {histogram_config}));

    CARTA::SetSpectralRequirements_SpectralConfig spectral_config;
    spectral_config.set_coordinate("z");
    spectral_config.add_stats_types(CARTA::StatsType::NumPixels);
    ASSERT_TRUE(region_handler.SetSpectralRequirements(region_id, file_id, frame, {spectral_config}));

    auto stats_pixels = [&]() {
        double value(-1.0);
        region_handler.FillRegionStatsData([&](CARTA::RegionStatsData data) { value = data.statistics(0).value(); }, region_id, file_id);
        return value;
    };
    auto histogram_pixels = [&]() {
        int num_pixels(-1);
        region_handler.FillRegionHistogramData(
            [&](CARTA::RegionHistogramData data) {
                const auto& bins = data.histograms().bins();
                num_pixels = std::accumulate(bins.begin(), bins.end(), 0);
            },
            region_id, file_id);
        return num_pixels;
    };
    auto spectral_pixels = [&](bool stokes_changed, int& num_callbacks) {
        double value(-1.0);
        num_callbacks = 0;
        region_handler.FillSpectralProfileData(
            [&](CARTA::SpectralProfileData data) {
                ++num_callbacks;
                std::memcpy(&value, data.profiles(0).raw_values_fp64().data(), sizeof(value));
            },
            region_id, file_id, stokes_changed);
        return value;
    };

    double initial_pixels = stats_pixels();
    ASSERT_GT(initial_pixels, 0.0);
    ASSERT_EQ(histogram_pixels(), initial_pixels);
    int num_callbacks(0);
    ASSERT_EQ(spectral_pixels(false, num_callbacks), initial_pixels);
    ASSERT_EQ(num_callbacks, 1);

    // Repeating the same spectral requirements clears new_stats so FillSpectralProfileData(..., false) skips sending
    ASSERT_TRUE(region_handler.SetSpectralRequirements(region_id, file_id, frame, {spectral_config}));
    spectral_pixels(false, num_callbacks);
    ASSERT_EQ(num_callbacks, 0);

    auto lc_before = region->GetLCRegion(file_id, csys, image_shape);
    ASSERT_TRUE(lc_before);

    // Rejected update keeps the LCRegion cache and the spectral requirement state; data are unchanged
    ASSERT_FALSE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, -1.0, 3.0}, 0.0, csys));
    EXPECT_EQ(region->GetLCRegion(file_id, csys, image_shape).get(), lc_before.get());
    spectral_pixels(false, num_callbacks);
    EXPECT_EQ(num_callbacks, 0);
    EXPECT_EQ(stats_pixels(), initial_pixels);
    EXPECT_EQ(histogram_pixels(), initial_pixels);
    EXPECT_EQ(spectral_pixels(true, num_callbacks), initial_pixels);
    EXPECT_EQ(num_callbacks, 1);

    // Unchanged valid update also keeps the LCRegion cache and the spectral requirement state
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, 4.0, 3.0}, 0.0, csys));
    EXPECT_EQ(region->GetLCRegion(file_id, csys, image_shape).get(), lc_before.get());
    spectral_pixels(false, num_callbacks);
    EXPECT_EQ(num_callbacks, 0);

    // Changing valid update clears caches and marks spectral requirements as new
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, 6.0, 3.0}, 0.0, csys));
    auto lc_after = region->GetLCRegion(file_id, csys, image_shape);
    ASSERT_TRUE(lc_after);
    EXPECT_NE(lc_after.get(), lc_before.get());

    double updated_pixels = stats_pixels();
    EXPECT_GT(updated_pixels, initial_pixels);
    EXPECT_EQ(histogram_pixels(), updated_pixels);
    EXPECT_EQ(spectral_pixels(false, num_callbacks), updated_pixels);
    EXPECT_EQ(num_callbacks, 1);
}

TEST_F(RegionTest, TypeChangeResetsRegionMask) {
    // A region changed to another type with the same points must not keep the mask and results of the old type (#1724)
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_10px_10px.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    int file_id(0);
    CARTA::SetStatsRequirements_StatsConfig stats_config;
    stats_config.set_coordinate("z");
    stats_config.add_stats_types(CARTA::StatsType::NumPixels);
    const std::vector<float> points = {4.0, 4.0, 6.0, 4.0};

    auto num_pixels = [&](carta::RegionHandler& region_handler, int region_id) {
        double value(-1);
        region_handler.FillRegionStatsData([&](CARTA::RegionStatsData data) { value = data.statistics(0).value(); }, region_id, file_id);
        return value;
    };
    auto new_region_pixels = [&](CARTA::RegionType type) {
        carta::RegionHandler region_handler;
        int region_id(-1);
        EXPECT_TRUE(SetRegion(region_handler, file_id, region_id, type, points, 0.0, csys));
        EXPECT_TRUE(region_handler.SetStatsRequirements(region_id, file_id, frame, {stats_config}));
        return num_pixels(region_handler, region_id);
    };
    double rectangle_pixels = new_region_pixels(CARTA::RegionType::RECTANGLE);
    double ellipse_pixels = new_region_pixels(CARTA::RegionType::ELLIPSE);
    ASSERT_GT(rectangle_pixels, 0);
    ASSERT_GT(ellipse_pixels, 0);
    ASSERT_NE(rectangle_pixels, ellipse_pixels);

    carta::RegionHandler region_handler;
    int region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, points, 0.0, csys));
    ASSERT_TRUE(region_handler.SetStatsRequirements(region_id, file_id, frame, {stats_config}));
    ASSERT_EQ(num_pixels(region_handler, region_id), rectangle_pixels);

    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::ELLIPSE, points, 0.0, csys));
    ASSERT_EQ(num_pixels(region_handler, region_id), ellipse_pixels);

    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RegionType::RECTANGLE, points, 0.0, csys));
    ASSERT_EQ(num_pixels(region_handler, region_id), rectangle_pixels);
}

TEST_F(RegionTest, ReferenceFileChangeResetsRegionCacheAndCoordSys) {
    // Changing reference_file_id alone counts as a region change: caches reset, _coord_sys updates, and spectral requirements are new.
    std::shared_ptr<Frame> frame0(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    std::shared_ptr<Frame> frame1(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    std::shared_ptr<Frame> frame2(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_iquv.fits"), "0"));
    auto csys0 = frame0->CoordinateSystem();
    auto csys1 = frame1->CoordinateSystem();
    auto csys2 = frame2->CoordinateSystem();
    auto shape0 = frame0->ImageShape();
    auto shape1 = frame1->ImageShape();
    auto shape2 = frame2->ImageShape();

    carta::RegionHandler region_handler;
    int region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, 0, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, 4.0, 3.0}, 0.0, csys0));
    auto region = region_handler.GetRegion(region_id);
    ASSERT_TRUE(region);

    CARTA::SetSpectralRequirements_SpectralConfig spectral_config;
    spectral_config.set_coordinate("z");
    spectral_config.add_stats_types(CARTA::StatsType::NumPixels);
    ASSERT_TRUE(region_handler.SetSpectralRequirements(region_id, 0, frame0, {spectral_config}));
    ASSERT_TRUE(region_handler.SetSpectralRequirements(region_id, 0, frame0, {spectral_config}));
    int num_callbacks(0);
    region_handler.FillSpectralProfileData([&](CARTA::SpectralProfileData) { ++num_callbacks; }, region_id, 0, false);
    ASSERT_EQ(num_callbacks, 0);

    auto lc_ref_before = region->GetLCRegion(0, csys0, shape0);
    auto lc_conv_before = region->GetLCRegion(1, csys1, shape1);
    ASSERT_TRUE(lc_ref_before);
    ASSERT_TRUE(lc_conv_before);
    EXPECT_EQ(region->CoordinateSystem().get(), csys0.get());
    EXPECT_FALSE(region->GetImageRegionMask(1).shape().empty());

    // Change only reference_file_id from 0 to 1
    ASSERT_TRUE(SetRegion(region_handler, 1, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, 4.0, 3.0}, 0.0, csys1));
    EXPECT_EQ(region->GetRegionState().reference_file_id, 1);
    EXPECT_EQ(region->CoordinateSystem().get(), csys1.get());
    EXPECT_TRUE(region->GetImageRegionMask(1).shape().empty());
    EXPECT_TRUE(region->GetImageRegionMask(0).shape().empty());

    auto lc_ref_after = region->GetLCRegion(1, csys1, shape1);
    ASSERT_TRUE(lc_ref_after);
    EXPECT_NE(lc_ref_after.get(), lc_ref_before.get());

    num_callbacks = 0;
    region_handler.FillSpectralProfileData([&](CARTA::SpectralProfileData) { ++num_callbacks; }, region_id, 0, false);
    EXPECT_EQ(num_callbacks, 1);

    // Change reference_file_id to an image with a different pixel scale (1"/px vs 10"/px) and verify matched conversion uses _coord_sys
    ASSERT_TRUE(SetRegion(region_handler, 2, region_id, CARTA::RegionType::RECTANGLE, {5.0, 5.0, 4.0, 3.0}, 0.0, csys2));
    EXPECT_EQ(region->CoordinateSystem().get(), csys2.get());
    auto lc_ref2 = region->GetLCRegion(2, csys2, shape2);
    ASSERT_TRUE(lc_ref2);
    EXPECT_EQ(lc_ref2->latticeShape(), shape2.getFirst(2));

    auto lc_matched0 = region->GetLCRegion(0, csys0, shape0);
    ASSERT_TRUE(lc_matched0);
    carta::Region expected_region(region->GetRegionState(), csys2);
    auto expected_lc0 = expected_region.GetLCRegion(0, csys0, shape0);
    ASSERT_TRUE(expected_lc0);
    EXPECT_EQ(lc_matched0->boundingBox().start(), expected_lc0->boundingBox().start());
    EXPECT_EQ(lc_matched0->boundingBox().end(), expected_lc0->boundingBox().end());
    EXPECT_LT(lc_matched0->boundingBox().length()(0), lc_ref_before->boundingBox().length()(0));
}

TEST_F(RegionTest, NonFiniteRotationIsRejected) {
    // A region with a NaN or infinite rotation has no meaningful mask: it is rejected when set or updated (#1724)
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    int file_id(0);
    const std::vector<float> points = {5.0, 5.0, 4.0, 2.0};

    for (auto type : {CARTA::RegionType::ELLIPSE, CARTA::RegionType::RECTANGLE, CARTA::RegionType::ANNELLIPSE}) {
        for (float rotation : {NAN, INFINITY, -INFINITY}) {
            carta::RegionHandler region_handler;
            int region_id(-1);
            EXPECT_FALSE(SetRegion(region_handler, file_id, region_id, type, points, rotation, csys))
                << "type " << type << " rotation " << rotation;
            EXPECT_FALSE(region_handler.GetRegion(region_id));

            region_id = -1;
            ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, type, points, 30.0, csys));
            auto region = region_handler.GetRegion(region_id);
            ASSERT_TRUE(region);
            auto state = region->GetRegionState();
            EXPECT_FALSE(SetRegion(region_handler, file_id, region_id, type, points, rotation, csys))
                << "type " << type << " rotation " << rotation;
            EXPECT_TRUE(region->GetRegionState() == state);
        }
    }
}

TEST_F(RegionTest, TypeChangeToAnnotationDuringLCRegion) {
    // Changing a closed region to an annotation while GetLCRegion() runs must not cache an LCRegion for the annotation.
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    auto image_shape = frame->ImageShape();
    int file_id(0);

    std::vector<CARTA::Point> points = {Message::Point(5, 5), Message::Point(4, 3)};
    RegionState rect_state(file_id, CARTA::RegionType::RECTANGLE, points, 0.0);
    RegionState ann_state(file_id, CARTA::RegionType::ANNRECTANGLE, points, 0.0);

    constexpr int num_threads(4);
    int num_cached_for_annotation(0), num_non_null_after(0);
    for (int i = 0; i < 500; ++i) {
        carta::Region region(rect_state, csys);
        std::atomic<int> num_ready(0);
        std::vector<std::thread> threads;
        for (int j = 0; j < num_threads; ++j) {
            threads.emplace_back([&]() {
                ++num_ready;
                while (num_ready < num_threads) {
                    std::this_thread::yield();
                }
                region.GetLCRegion(file_id, csys, image_shape);
            });
        }

        while (num_ready < num_threads) {
            std::this_thread::yield();
        }
        ASSERT_TRUE(region.UpdateRegion(ann_state));
        for (auto& thread : threads) {
            thread.join();
        }

        num_cached_for_annotation += !region.GetImageRegionMask(file_id).shape().empty();
        num_non_null_after += (region.GetLCRegion(file_id, csys, image_shape) != nullptr);
    }
    EXPECT_EQ(num_cached_for_annotation, 0);
    EXPECT_EQ(num_non_null_after, 0);
}

TEST_F(RegionTest, ReferenceFileChangeDuringLCRegion) {
    // Changing reference_file_id while other threads call GetLCRegion() or GetImageRegionMask() must never return or cache an LCRegion
    // whose shape disagrees with the requested file.
    std::shared_ptr<Frame> frame0(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    std::shared_ptr<Frame> frame1(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_iquv.fits"), "0"));
    auto csys0 = frame0->CoordinateSystem();
    auto csys1 = frame1->CoordinateSystem();
    auto shape0 = frame0->ImageShape();
    auto shape1 = frame1->ImageShape();

    std::vector<CARTA::Point> points = {Message::Point(5, 5)};
    RegionState state0(0, CARTA::RegionType::POINT, points, 0.0);
    RegionState state1(1, CARTA::RegionType::POINT, points, 0.0);

    carta::Region region(state0, csys0);
    std::atomic<bool> stop(false);
    std::atomic<int> num_wrong_shape(0);
    std::vector<std::thread> readers;

    for (int i = 0; i < 2; ++i) {
        readers.emplace_back([&]() {
            while (!stop) {
                auto lc = region.GetLCRegion(0, csys0, shape0);
                if (lc && (lc->ndim() != shape0.size() || lc->latticeShape() != shape0)) {
                    ++num_wrong_shape;
                }
                region.GetImageRegionMask(0);
            }
        });
        readers.emplace_back([&]() {
            while (!stop) {
                auto lc = region.GetLCRegion(1, csys1, shape1);
                if (lc && (lc->ndim() != shape1.size() || lc->latticeShape() != shape1)) {
                    ++num_wrong_shape;
                }
                region.GetImageRegionMask(1);
            }
        });
    }

    for (int i = 0; i < 1000; ++i) {
        ASSERT_TRUE(region.UpdateRegion(state1, nullptr, csys1));
        std::this_thread::sleep_for(std::chrono::microseconds(20));
        ASSERT_TRUE(region.UpdateRegion(state0, nullptr, csys0));
        std::this_thread::sleep_for(std::chrono::microseconds(20));
    }

    stop = true;
    for (auto& reader : readers) {
        reader.join();
    }
    EXPECT_EQ(num_wrong_shape.load(), 0);
}

TEST_F(RegionTest, ConcurrentUpdatesLeaveLCRegionOfFinalState) {
    // Several threads update one region while another reads its LCRegion. Whichever update comes last, the cached
    // LCRegion must be the one of the final state, not of an update that was overwritten.
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
    auto csys = frame->CoordinateSystem();
    auto image_shape = frame->ImageShape();
    int file_id(0);

    auto region_state = [&](float width) {
        return RegionState(file_id, CARTA::RegionType::RECTANGLE, {Message::Point(5, 5), Message::Point(width, 3)}, 0.0);
    };

    int num_wrong(0);
    for (int round = 0; round < 100; ++round) {
        carta::Region region(region_state(6), csys);
        std::atomic<bool> stop(false);
        std::thread reader([&]() {
            while (!stop) {
                region.GetLCRegion(file_id, csys, image_shape);
            }
        });
        std::vector<std::thread> writers;
        for (float width : {2.0f, 4.0f}) {
            writers.emplace_back([&, width]() {
                for (int i = 0; i < 100; ++i) {
                    region.UpdateRegion(region_state(width));
                    std::this_thread::sleep_for(std::chrono::microseconds(20));
                }
            });
        }
        for (auto& writer : writers) {
            writer.join();
        }
        stop = true;
        reader.join();

        auto final_width = region.GetRegionState().control_points[1].x();
        auto lc_region = region.GetLCRegion(file_id, csys, image_shape);
        ASSERT_TRUE(lc_region);
        num_wrong += (lc_region->shape()(0) != final_width + 1);
    }
    EXPECT_EQ(num_wrong, 0);
}

TEST_F(RegionTest, ChangeRotationDuringLCRegion) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    auto image_shape = frame->ImageShape();
    int file_id(0);

    // Both rectangles are wider than they are high
    std::vector<CARTA::Point> small = {Message::Point(5, 5), Message::Point(2, 1)}, large = {Message::Point(5, 5), Message::Point(6, 1)};
    RegionState unrotated(file_id, CARTA::RegionType::RECTANGLE, small, 0.0);
    RegionState rotated(file_id, CARTA::RegionType::RECTANGLE, large, 90.0);
    auto get_shape = [&](carta::Region& region) { return region.GetLCRegion(file_id, csys, image_shape)->shape(); };
    carta::Region region(unrotated, csys), rotated_region(rotated, csys);
    auto unrotated_shape = get_shape(region), rotated_shape = get_shape(rotated_region);

    std::atomic<bool> stop(false);
    std::atomic<int> num_shapes(0), num_wrong(0);
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&]() {
            while (!stop) {
                auto shape = get_shape(region);
                ++num_shapes;
                num_wrong += !shape.isEqual(unrotated_shape) && !shape.isEqual(rotated_shape);
            }
        });
    }
    auto end = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (std::chrono::steady_clock::now() < end) {
        region.UpdateRegion(rotated);
        region.UpdateRegion(unrotated);
    }
    stop = true;
    for (auto& thread : threads) {
        thread.join();
    }
    EXPECT_GT(num_shapes, 0);
    EXPECT_EQ(num_wrong, 0);
}

TEST_F(RegionTest, LCRegionIsNotOlderThanRegionState) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "500x500.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    auto image_shape = frame->ImageShape();

    for (int file_id : {0, 1}) { // reference image and matched image
        // Regions only grow, so the LCRegion must not be smaller than the state before it
        auto region_state = [](float width) {
            return RegionState(0, CARTA::RegionType::RECTANGLE, {Message::Point(250, 250), Message::Point(width, 2)}, 0.0);
        };
        std::atomic<int> num_old(0), num_lc_regions(0);
        for (int i = 0; i < 20; ++i) {
            carta::Region region(region_state(2), csys);
            std::atomic<bool> stop(false);
            std::thread reader([&]() {
                while (!stop) {
                    auto state = region.GetRegionState();
                    auto lc_region = region.GetLCRegion(file_id, csys, image_shape);
                    if (lc_region) {
                        ++num_lc_regions;
                        num_old += (lc_region->shape()(0) < state.control_points[1].x());
                    }
                }
            });
            for (int width = 4; width < 400; width += 2) {
                region.UpdateRegion(region_state(width));
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
            stop = true;
            reader.join();
        }
        EXPECT_GT(num_lc_regions, 0);
        EXPECT_EQ(num_old, 0) << "file " << file_id;
    }
}

TEST_F(RegionTest, ImportSeveralRegionsInSeveralThreads) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    carta::RegionHandler region_handler;
    constexpr int num_threads(4), num_imports(50);

    // Each thread imports boxes of its own width. One region is invalid, because its width is not a number.
    std::vector<std::map<int, CARTA::RegionInfo>> imported(num_threads);
    std::vector<std::thread> threads;
    for (int i = 0; i < num_threads; ++i) {
        threads.emplace_back([&, i]() {
            std::string box = fmt::format("box(5,5,{},3)\n", i + 1);
            for (int j = 0; j < num_imports; ++j) {
                CARTA::ImportRegionAck import_ack;
                region_handler.ImportRegion(0, frame, CARTA::DS9_REG, "image\n" + box + "box(5,5,nan,3)\n" + box, false, import_ack);
                imported[i].insert(import_ack.regions().begin(), import_ack.regions().end());
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }

    std::set<int> region_ids;
    for (int i = 0; i < num_threads; ++i) {
        EXPECT_EQ(imported[i].size(), 2 * num_imports);
        for (auto& [region_id, region_info] : imported[i]) {
            region_ids.insert(region_id);
            auto region = region_handler.GetRegion(region_id);
            ASSERT_TRUE(region);
            EXPECT_EQ(region->GetRegionState().control_points[1].x(), i + 1);
            EXPECT_EQ(region_info.control_points(1).x(), i + 1);
        }
    }
    EXPECT_EQ(region_ids.size(), 2 * num_threads * num_imports);
}

TEST_F(RegionTest, ImportRegionsWhileTemporaryRegionsChange) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    carta::RegionHandler region_handler;
    const int file_id(0), num_imports(2000);

    // Workers set and remove temporary regions, as for a PV image
    std::atomic<bool> stop(false);
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&]() {
            while (!stop) {
                std::vector<int> region_ids(50, TEMP_REGION_ID);
                for (auto& region_id : region_ids) {
                    SetRegion(region_handler, file_id, region_id, CARTA::RECTANGLE, {5, 5, 4, 3}, 0, csys);
                }
                for (auto& region_id : region_ids) {
                    region_handler.RemoveRegion(region_id);
                }
            }
        });
    }

    std::set<int> region_ids;
    for (int i = 0; i < num_imports; ++i) {
        CARTA::ImportRegionAck import_ack;
        region_handler.ImportRegion(file_id, frame, CARTA::DS9_REG, "image\nbox(5,5,4,3)", false, import_ack);
        for (auto& region : import_ack.regions()) {
            region_ids.insert(region.first);
        }
    }
    stop = true;
    for (auto& thread : threads) {
        thread.join();
    }
    EXPECT_EQ(region_ids.size(), num_imports);
}

// Image must be 10x10 pixels
static void RequestDataWhileRegionsChange(const fs::path& image_path, bool remove_regions) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
    auto csys = frame->CoordinateSystem();
    carta::RegionHandler region_handler;

    // If regions are removed, they are recreated in the same order, so their ids are reused
    constexpr int file_id(0), box_id(1), line_id(2);

    // Set or move a box and a line region, with requirements for each type of data stream
    auto set_regions = [&](float box_width) {
        int new_box_id(region_handler.GetRegion(box_id) ? box_id : -1);
        int new_line_id(region_handler.GetRegion(line_id) ? line_id : -1);
        bool ok = RegionTest::SetRegion(region_handler, file_id, new_box_id, CARTA::RECTANGLE, {5, 5, box_width, 3}, 0, csys);
        ok &= RegionTest::SetRegion(region_handler, file_id, new_line_id, CARTA::LINE, {1, 1, 8, 8}, 0, csys);
        ok &= (new_box_id == box_id) && (new_line_id == line_id);

        CARTA::HistogramConfig histogram_config;
        histogram_config.set_coordinate("z");
        histogram_config.set_channel(CURRENT_Z);
        histogram_config.set_num_bins(2);
        ok &= region_handler.SetHistogramRequirements(box_id, file_id, frame, {histogram_config});

        CARTA::SetStatsRequirements_StatsConfig stats_config;
        stats_config.add_stats_types(CARTA::StatsType::NumPixels);
        ok &= region_handler.SetStatsRequirements(box_id, file_id, frame, {stats_config});

        CARTA::SetSpectralRequirements_SpectralConfig spectral_config;
        spectral_config.set_coordinate("z");
        spectral_config.add_stats_types(CARTA::StatsType::NumPixels);
        ok &= region_handler.SetSpectralRequirements(box_id, file_id, frame, {spectral_config});

        CARTA::SetSpatialRequirements_SpatialConfig spatial_config;
        spatial_config.set_width(3);
        ok &= region_handler.SetSpatialRequirements(line_id, file_id, frame, {spatial_config});
        return ok;
    };

    // Number of pixels from each data stream for the box region
    auto histogram_pixels = [&]() {
        int num_pixels(0);
        region_handler.FillRegionHistogramData(
            [&](CARTA::RegionHistogramData data) {
                const auto& bins = data.histograms().bins();
                num_pixels = std::accumulate(bins.begin(), bins.end(), 0);
            },
            box_id, file_id);
        return num_pixels;
    };
    auto stats_pixels = [&]() {
        int num_pixels(0);
        region_handler.FillRegionStatsData([&](CARTA::RegionStatsData data) { num_pixels = data.statistics(0).value(); }, box_id, file_id);
        return num_pixels;
    };
    auto spectral_pixels = [&]() {
        int num_pixels(0);
        region_handler.FillSpectralProfileData(
            [&](CARTA::SpectralProfileData data) {
                double value(0.0); // profile is sent as bytes
                std::memcpy(&value, data.profiles(0).raw_values_fp64().data(), sizeof(value));
                num_pixels = value;
            },
            box_id, file_id, true);
        return num_pixels;
    };
    auto spatial_profile = [&]() { region_handler.FillSpatialProfileData([](CARTA::SpatialProfileData data) {}, file_id, line_id); };
    auto pv_line_profiles = [&]() {
        CARTA::PvRequest pv_request;
        pv_request.set_file_id(file_id);
        pv_request.set_region_id(line_id);
        pv_request.set_width(3);
        CARTA::PvResponse pv_response;
        carta::GeneratedImage pv_image;
        region_handler.CalculatePvImage(
            pv_request, frame, [](float progress) {}, pv_response, pv_image);
    };

    ASSERT_TRUE(set_regions(4));

    // Workers keep running while regions change
    std::atomic<bool> stop(false);
    std::vector<std::function<void()>> tasks = {histogram_pixels, stats_pixels, spectral_pixels, spatial_profile, pv_line_profiles};
    std::vector<std::thread> threads;
    for (auto& task : tasks) {
        threads.emplace_back([&stop, &task]() {
            while (!stop) {
                task();
            }
        });
    }

    int num_set_failed(0), num_wrong_histogram(0), num_wrong_stats(0), num_wrong_spectral(0);
    for (int i = 0; i < 300; ++i) {
        if (remove_regions) {
            region_handler.RemoveRegion(box_id);
            region_handler.RemoveRegion(line_id);
        }

        // Change the size, to find any result for the previous region
        int box_width = (i % 2 == 0) ? 2 : 4;
        int expected_pixels = (box_width + 1) * 3;
        num_set_failed += !set_regions(box_width);
        num_wrong_histogram += (histogram_pixels() != expected_pixels);
        num_wrong_stats += (stats_pixels() != expected_pixels);
        num_wrong_spectral += (spectral_pixels() != expected_pixels);
    }

    stop = true;
    for (auto& thread : threads) {
        thread.join();
    }

    ASSERT_EQ(num_set_failed, 0);
    ASSERT_EQ(num_wrong_histogram, 0);
    ASSERT_EQ(num_wrong_stats, 0);
    ASSERT_EQ(num_wrong_spectral, 0);
}

TEST_F(RegionTest, MoveRegionsWhileWorkersRun) {
    RequestDataWhileRegionsChange(FitsImages() / "noise_3d.fits", false);
}

TEST_F(RegionTest, MoveRegionsWhileWorkersRunHdf5) {
    RequestDataWhileRegionsChange(Hdf5Images() / "noise_iquv.hdf5", false);
}

TEST_F(RegionTest, RemoveAndRecreateRegionsWhileWorkersRun) {
    RequestDataWhileRegionsChange(FitsImages() / "noise_3d.fits", true);
}

TEST_F(RegionTest, RemoveAndRecreateRegionsWhileWorkersRunHdf5) {
    RequestDataWhileRegionsChange(Hdf5Images() / "noise_iquv.hdf5", true);
}

TEST_F(RegionTest, OpenAndCloseFilesWhileWorkersRun) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RECTANGLE, {5, 5, 4, 3}, 0, frame->CoordinateSystem()));
    CARTA::SetStatsRequirements_StatsConfig stats_config;
    stats_config.add_stats_types(CARTA::StatsType::NumPixels);
    ASSERT_TRUE(region_handler.SetStatsRequirements(region_id, file_id, frame, {stats_config}));

    // Workers request data for the first file, which stays open
    std::atomic<bool> stop(false);
    std::atomic<int> num_no_data(0);
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        threads.emplace_back([&]() {
            while (!stop) {
                num_no_data += !region_handler.FillRegionStatsData([](CARTA::RegionStatsData data) {}, region_id, file_id);
            }
        });
    }

    // Open and close enough other files to make the map of files grow
    constexpr int num_files(40);
    int num_set_failed(0);
    for (int i = 0; i < 2000; ++i) {
        for (int other_id = 1; other_id <= num_files; ++other_id) {
            num_set_failed += !region_handler.SetStatsRequirements(region_id, other_id, frame, {stats_config});
        }
        for (int other_id = 1; other_id <= num_files; ++other_id) {
            region_handler.RemoveFrame(other_id);
        }
    }
    stop = true;
    for (auto& thread : threads) {
        thread.join();
    }
    ASSERT_EQ(num_set_failed, 0);
    ASSERT_EQ(num_no_data, 0);
}

// PV images and PV previews use temporary regions, and can remove one while another gets the same id
TEST_F(RegionTest, RemoveTemporaryRegionsInSeveralThreads) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    auto csys = frame->CoordinateSystem();
    carta::RegionHandler region_handler;
    const int file_id(0);
    const std::vector<float> points = {5, 5, 4, 3};

    std::atomic<bool> stop(false);
    std::thread thread([&]() {
        while (!stop) {
            int region_id(TEMP_REGION_ID);
            SetRegion(region_handler, file_id, region_id, CARTA::RECTANGLE, points, 0, csys);
            region_handler.RemoveRegion(region_id);
        }
    });

    CARTA::SetSpectralRequirements_SpectralConfig config;
    config.set_coordinate("z");
    config.add_stats_types(CARTA::StatsType::Mean);
    int num_no_profile(0);
    for (int i = 0; i < 400; ++i) {
        int region_id(TEMP_REGION_ID);
        SetRegion(region_handler, file_id, region_id, CARTA::RECTANGLE, points, 0, csys);
        region_handler.SetSpectralRequirements(region_id, file_id, frame, {config});
        bool has_profile(false);
        region_handler.FillSpectralProfileData(
            [&](CARTA::SpectralProfileData data) { has_profile = (data.progress() == 1.0); }, region_id, file_id, false);
        num_no_profile += !has_profile;
        region_handler.RemoveRegion(region_id);
    }
    stop = true;
    thread.join();
    ASSERT_EQ(num_no_profile, 0);
}

// Both computed Stokes use the same computed image in the loader
TEST_F(RegionTest, ComputedStokesStatisticsInSeveralThreads) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(Hdf5Images() / "noise_iquv.hdf5"), "0"));
    carta::RegionHandler region_handler;
    const int file_id(0);
    const std::vector<std::string> coordinates = {"Plinearz", "Ptotalz"};
    std::vector<int> region_ids = {-1, -1};

    auto get_sum = [&](int i, const std::vector<float>& points) {
        CARTA::SetStatsRequirements_StatsConfig config;
        config.set_coordinate(coordinates[i]);
        config.add_stats_types(CARTA::StatsType::Sum);
        double sum(0.0);
        // Set the region again to clear its cache
        if (SetRegion(region_handler, file_id, region_ids[i], CARTA::RECTANGLE, points, 0, frame->CoordinateSystem()) &&
            region_handler.SetStatsRequirements(region_ids[i], file_id, frame, {config})) {
            region_handler.FillRegionStatsData(
                [&](CARTA::RegionStatsData data) { sum = data.statistics(0).value(); }, region_ids[i], file_id);
        }
        return sum;
    };

    const std::vector<std::vector<float>> points = {{5, 5, 4, 3}, {5, 5, 2, 3}};
    std::vector<std::vector<double>> expected(2);
    for (int i = 0; i < 2; ++i) {
        expected[i] = {get_sum(i, points[0]), get_sum(i, points[1])};
        ASSERT_GT(expected[i][0], 0.0);
        ASSERT_NE(expected[i][0], expected[i][1]);
    }

    std::atomic<int> num_wrong(0);
    std::vector<std::thread> threads;
    for (int i = 0; i < 2; ++i) {
        threads.emplace_back([&, i]() {
            for (int j = 0; j < 100; ++j) {
                num_wrong += (get_sum(i, points[j % 2]) != expected[i][j % 2]);
            }
        });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    ASSERT_EQ(num_wrong, 0);
}

// The HDF5 library is not thread-safe, so saving an image must not use it while a worker reads the image
TEST_F(RegionTest, SaveHdf5ImageWhileWorkersRun) {
    auto folder = TestRoot() / "data" / "generated" / "save_hdf5_image";
    fs::remove_all(folder);
    fs::create_directories(folder);

    for (std::string name : {"10x10.hdf5", "10x10x10.hdf5", "noise_iquv.hdf5"}) {
        auto num_open_files = H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_FILE);

        // Do not load the image cache, so that the workers read the file
        bool load_image_cache(false);
        std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(Hdf5Images() / name), "0", DEFAULT_Z, load_image_cache));
        carta::RegionHandler region_handler;
        int file_id(0), region_id(-1);
        ASSERT_TRUE(SetRegion(region_handler, file_id, region_id, CARTA::RECTANGLE, {5, 5, 4, 3}, 0, frame->CoordinateSystem()));
        auto region = region_handler.GetRegion(region_id);

        std::atomic<bool> stop(false);
        std::atomic<int> num_read_failed(0);
        std::vector<std::thread> threads;
        for (int i = 0; i < 3; ++i) {
            threads.emplace_back([&]() {
                auto slicer = frame->GetImageSlicer(AxisRange(0), 0);
                std::vector<float> data(slicer.slicer.length().product());
                while (!stop) {
                    num_read_failed += !frame->GetSlicerData(slicer, data.data());
                    std::this_thread::sleep_for(std::chrono::microseconds(50)); // let the save get the lock
                }
            });
        }

        int num_failed(0);
        for (int i = 0; i < 50; ++i) {
            CARTA::SaveFile save_file;
            save_file.set_output_file_directory(folder.string());
            save_file.set_output_file_name("saved.fits");
            save_file.set_output_file_type(CARTA::FileType::FITS);
            save_file.set_rest_freq(NAN);
            save_file.set_overwrite(true);
            save_file.set_keep_degenerate(true);
            CARTA::SaveFileAck ack;
            frame->SaveFile("/", save_file, ack, (i % 2 == 0) ? region : nullptr);
            num_failed += !ack.success();
        }
        stop = true;
        for (auto& thread : threads) {
            thread.join();
        }
        EXPECT_EQ(num_failed, 0) << name;
        EXPECT_EQ(num_read_failed, 0) << name;

        // A saved image that is not released keeps the file open
        frame.reset();
        EXPECT_EQ(H5Fget_obj_count(H5F_OBJ_ALL, H5F_OBJ_FILE), num_open_files) << name;
    }
    fs::remove_all(folder);
}

TEST_F(RegionTest, SetSpectralRequirementsInSeveralThreads) {
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"));
    CARTA::SetSpectralRequirements_SpectralConfig spectral_config;
    spectral_config.set_coordinate("z");
    spectral_config.add_stats_types(CARTA::StatsType::NumPixels);

    // Each thread uses its own files, so the map of requirements grows while other threads use it
    constexpr int num_rounds(20), num_threads(4), num_files(500);
    std::atomic<int> num_set_failed(0);
    for (int i = 0; i < num_rounds; ++i) {
        carta::RegionHandler region_handler;
        int region_id(-1);
        ASSERT_TRUE(SetRegion(region_handler, 0, region_id, CARTA::RECTANGLE, {5, 5, 4, 3}, 0, frame->CoordinateSystem()));

        std::vector<std::thread> threads;
        for (int j = 0; j < num_threads; ++j) {
            threads.emplace_back([&, j]() {
                for (int file_id = j * num_files; file_id < (j + 1) * num_files; ++file_id) {
                    num_set_failed += !region_handler.SetSpectralRequirements(region_id, file_id, frame, {spectral_config});
                    num_set_failed += !region_handler.SetSpectralRequirements(region_id, file_id, frame, {});
                }
            });
        }
        for (auto& thread : threads) {
            thread.join();
        }
    }
    ASSERT_EQ(num_set_failed, 0);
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
