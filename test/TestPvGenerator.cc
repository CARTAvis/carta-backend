/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <atomic>
#include <future>
#include <thread>

#include "CommonTestUtilities.h"
#include "ImageData/FileLoader.h"
#include "ImageGenerators/ImageGenerator.h"
#include "Region/Region.h"
#include "Region/RegionHandler.h"
#include "src/Frame/Frame.h"

using namespace carta;

using ::testing::FloatNear;
using ::testing::Pointwise;

class PvGeneratorTest : public ::testing::Test {
public:
    static CARTA::PvRequest PvRequest(
        int32_t file_id, int32_t region_id, int32_t width, int z_min = -1, int32_t z_max = -1, bool reverse = false, bool keep = false) {
        CARTA::PvRequest message;
        message.set_file_id(file_id);
        message.set_region_id(region_id);
        message.set_width(width);

        if (z_min >= 0 && z_max >= 0) {
            auto spectral_range = message.mutable_spectral_range();
            spectral_range->set_min(z_min);
            spectral_range->set_max(z_max);
        }

        message.set_reverse(reverse);
        message.set_keep(keep);
        return message;
    }

    static void SetPvCut(carta::RegionHandler& region_handler, int file_id, int& region_id, std::vector<float>& endpoints,
        std::shared_ptr<casacore::CoordinateSystem> csys, bool is_annotation = false) {
        // Define RegionState for line region
        std::vector<CARTA::Point> control_points;
        for (size_t i = 0; i < endpoints.size(); i += 2) {
            control_points.push_back(Message::Point(endpoints[i], endpoints[i + 1]));
        }

        CARTA::RegionType type(CARTA::RegionType::LINE);
        if (endpoints.size() > 4) {
            type = is_annotation ? CARTA::RegionType::ANNPOLYLINE : CARTA::RegionType::POLYLINE;
        } else if (is_annotation) {
            type = CARTA::RegionType::ANNLINE;
        }

        RegionState region_state(file_id, type, control_points, 0.0);

        // Set region
        region_handler.SetRegion(region_id, region_state, csys);
    }

    void SetUp() {
        setenv("HDF5_USE_FILE_LOCKING", "FALSE", 0);
    }

    static void TestAveragingWidthRange(int width, bool expected_width_range) {
        auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
        auto loader = carta::FileLoader::GetLoader(image_path);
        std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
        carta::RegionHandler region_handler;
        int file_id(0), region_id(-1);
        std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0}; // Set line region [0, 0] to [9, 9]
        SetPvCut(region_handler, file_id, region_id, endpoints, frame->CoordinateSystem());

        // Request PV image
        auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width);
        auto progress_callback = [&](float progress) {};
        CARTA::PvResponse pv_response;
        carta::GeneratedImage pv_image;
        region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);

        if (expected_width_range) {
            EXPECT_TRUE(pv_response.success());
            EXPECT_FALSE(pv_response.cancel());
            EXPECT_NE(pv_image.image.get(), nullptr);
            EXPECT_TRUE(pv_response.message().empty());
        } else {
            EXPECT_FALSE(pv_response.success());
            EXPECT_FALSE(pv_response.cancel());
            EXPECT_EQ(pv_image.image.get(), nullptr);
            EXPECT_FALSE(pv_response.message().empty());
        }
    }
};

TEST_F(PvGeneratorTest, FitsPvImage) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image with spectral coordinate axis
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Image coordinate system
    auto csys = frame->CoordinateSystem();
    int image_spectral_axis = csys->spectralAxisNumber();
    auto image_spectral_name = csys->worldAxisNames()(image_spectral_axis);
    auto image_axis_increment = csys->increment();
    auto image_axis_units = csys->worldAxisUnits();
    auto image_cdelt2 = casacore::Quantity(image_axis_increment(1), image_axis_units(1));
    auto image_cdelt2_arcmin = image_cdelt2.get("arcmin").getValue();

    // Set line region [0, 0] to [9, 9]
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, csys);

    // Request PV image
    int width(3);
    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width);
    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);

    EXPECT_TRUE(pv_response.success());
    EXPECT_FALSE(pv_response.cancel());
    EXPECT_NE(pv_image.image.get(), nullptr);

    // Check PV coordinate system
    auto pv_coord_sys = pv_image.image->coordinates();
    EXPECT_EQ(pv_coord_sys.nCoordinates(), 2);
    EXPECT_TRUE(pv_coord_sys.hasLinearCoordinate());
    EXPECT_TRUE(pv_coord_sys.hasSpectralAxis());

    auto pv_linear_axes = pv_coord_sys.linearAxesNumbers();
    int pv_spectral_axis(pv_coord_sys.spectralAxisNumber());
    EXPECT_EQ(pv_linear_axes.size(), 2);
    EXPECT_EQ(pv_linear_axes(0), 0);
    EXPECT_EQ(pv_linear_axes(1), -1);
    EXPECT_EQ(pv_spectral_axis, 1);

    auto pv_linear_axis = pv_linear_axes(0);
    auto pv_axis_names = pv_coord_sys.worldAxisNames();
    auto pv_increment = pv_coord_sys.increment();
    auto pv_reference_value = pv_coord_sys.referenceValue();
    auto pv_axis_units = pv_coord_sys.worldAxisUnits();

    // Check linear (P) axis
    EXPECT_EQ(pv_axis_names(pv_linear_axis), "Offset");
    EXPECT_EQ(pv_axis_units(pv_linear_axis), "arcmin");
    EXPECT_FLOAT_EQ(pv_increment(pv_linear_axis), image_cdelt2_arcmin);
    EXPECT_EQ(pv_reference_value(pv_linear_axis), 0.0);

    // Check spectral (V) axis
    EXPECT_EQ(pv_axis_names(pv_spectral_axis), image_spectral_name);
    EXPECT_EQ(pv_increment(pv_spectral_axis), image_axis_increment(image_spectral_axis));
    EXPECT_EQ(pv_axis_units(pv_spectral_axis), image_axis_units(image_spectral_axis));

    // Check data
    casacore::Array<float> pv_data;
    pv_image.image->get(pv_data);
    EXPECT_EQ(pv_data.shape().size(), 2);
    EXPECT_EQ(pv_data.shape()(1), frame->Depth());
    EXPECT_FALSE(allEQ(pv_data, NAN));
}

TEST_F(PvGeneratorTest, FitsPvImageHorizontalCut) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image with spectral coordinate axis
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Image coordinate system
    auto csys = frame->CoordinateSystem();
    int image_spectral_axis = csys->spectralAxisNumber();
    auto image_spectral_name = csys->worldAxisNames()(image_spectral_axis);
    auto image_axis_increment = csys->increment();
    auto image_axis_units = csys->worldAxisUnits();
    auto image_cdelt2 = casacore::Quantity(image_axis_increment(1), image_axis_units(1));
    auto image_cdelt2_arcsec = image_cdelt2.get("arcsec").getValue();

    // Set line region at y=5
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {9.0, 5.0, 1.0, 5.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, csys);

    // Request PV image
    int width(1);
    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width);
    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);

    EXPECT_TRUE(pv_response.success());
    EXPECT_FALSE(pv_response.cancel());
    EXPECT_NE(pv_image.image.get(), nullptr);

    // Check PV coordinate system
    auto pv_coord_sys = pv_image.image->coordinates();
    EXPECT_EQ(pv_coord_sys.nCoordinates(), 2);
    EXPECT_TRUE(pv_coord_sys.hasLinearCoordinate());
    EXPECT_TRUE(pv_coord_sys.hasSpectralAxis());

    auto pv_linear_axes = pv_coord_sys.linearAxesNumbers();
    int pv_spectral_axis(pv_coord_sys.spectralAxisNumber());
    EXPECT_EQ(pv_linear_axes.size(), 2);
    EXPECT_EQ(pv_linear_axes(0), 0);
    EXPECT_EQ(pv_linear_axes(1), -1);
    EXPECT_EQ(pv_spectral_axis, 1);

    auto pv_linear_axis = pv_linear_axes(0);
    auto pv_axis_names = pv_coord_sys.worldAxisNames();
    auto pv_increment = pv_coord_sys.increment();
    auto pv_reference_value = pv_coord_sys.referenceValue();
    auto pv_axis_units = pv_coord_sys.worldAxisUnits();

    // Check linear (P) axis
    EXPECT_EQ(pv_axis_names(pv_linear_axis), "Offset");
    EXPECT_EQ(pv_axis_units(pv_linear_axis), "arcsec");
    EXPECT_FLOAT_EQ(pv_increment(pv_linear_axis), image_cdelt2_arcsec);
    EXPECT_EQ(pv_reference_value(pv_linear_axis), 0.0);

    // Check spectral (V) axis
    EXPECT_EQ(pv_axis_names(pv_spectral_axis), image_spectral_name);
    EXPECT_EQ(pv_increment(pv_spectral_axis), image_axis_increment(image_spectral_axis));
    EXPECT_EQ(pv_axis_units(pv_spectral_axis), image_axis_units(image_spectral_axis));

    // Check data
    casacore::Array<float> pv_data;
    pv_image.image->get(pv_data);
    EXPECT_EQ(pv_data.shape().size(), 2);
    EXPECT_EQ(pv_data.shape()(0), 9);
    EXPECT_EQ(pv_data.shape()(1), frame->Depth());

    // Read image data slice
    FitsDataReader reader(image_path);
    auto image_data = reader.ReadRegion({1, 5, 0}, {10, 6, 10});

    EXPECT_EQ(pv_data.size(), image_data.size());
    EXPECT_THAT(pv_data.tovector(), Pointwise(FloatNear(1e-5), image_data));
}

TEST_F(PvGeneratorTest, FitsPvImageVerticalCut) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Image coordinate system
    auto csys = frame->CoordinateSystem();
    int image_spectral_axis = csys->spectralAxisNumber();
    auto image_spectral_name = csys->worldAxisNames()(image_spectral_axis);
    auto image_axis_increment = csys->increment();
    auto image_axis_units = csys->worldAxisUnits();
    auto image_cdelt2 = casacore::Quantity(image_axis_increment(1), image_axis_units(1));
    auto image_cdelt2_arcsec = image_cdelt2.get("arcsec").getValue();

    // Set line region at y=5
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {5.0, 9.0, 5.0, 1.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, csys);

    // Request PV image
    int width(1);
    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width);
    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);

    EXPECT_TRUE(pv_response.success());
    EXPECT_FALSE(pv_response.cancel());
    EXPECT_NE(pv_image.image.get(), nullptr);

    // Check PV coordinate system
    auto pv_coord_sys = pv_image.image->coordinates();
    EXPECT_EQ(pv_coord_sys.nCoordinates(), 2);
    EXPECT_EQ(pv_coord_sys.hasLinearCoordinate(), true);
    EXPECT_TRUE(pv_coord_sys.hasSpectralAxis());

    auto pv_linear_axes = pv_coord_sys.linearAxesNumbers();
    int pv_spectral_axis(pv_coord_sys.spectralAxisNumber());
    EXPECT_EQ(pv_linear_axes.size(), 2);
    EXPECT_EQ(pv_linear_axes(0), 0);
    EXPECT_EQ(pv_linear_axes(1), -1);
    EXPECT_EQ(pv_spectral_axis, 1);

    auto pv_linear_axis = pv_linear_axes(0);
    auto pv_axis_names = pv_coord_sys.worldAxisNames();
    auto pv_increment = pv_coord_sys.increment();
    auto pv_reference_value = pv_coord_sys.referenceValue();
    auto pv_axis_units = pv_coord_sys.worldAxisUnits();

    // Check linear (P) axis
    EXPECT_EQ(pv_axis_names(pv_linear_axis), "Offset");
    EXPECT_EQ(pv_axis_units(pv_linear_axis), "arcsec");
    EXPECT_FLOAT_EQ(pv_increment(pv_linear_axis), image_cdelt2_arcsec);
    EXPECT_EQ(pv_reference_value(pv_linear_axis), 0.0);

    // Check spectral (V) axis
    EXPECT_EQ(pv_axis_names(pv_spectral_axis), image_spectral_name);
    EXPECT_EQ(pv_increment(pv_spectral_axis), image_axis_increment(image_spectral_axis));
    EXPECT_EQ(pv_axis_units(pv_spectral_axis), image_axis_units(image_spectral_axis));

    // Check data
    casacore::Array<float> pv_data;
    pv_image.image->get(pv_data);
    EXPECT_EQ(pv_data.shape().size(), 2);
    EXPECT_EQ(pv_data.shape()(0), 9);
    EXPECT_EQ(pv_data.shape()(1), frame->Depth());

    // Read image data slice
    FitsDataReader reader(image_path);
    auto image_data = reader.ReadRegion({5, 1, 0}, {6, 10, 10});

    EXPECT_EQ(pv_data.size(), image_data.size());
    EXPECT_THAT(pv_data.tovector(), Pointwise(FloatNear(1e-5), image_data));
}

TEST_F(PvGeneratorTest, TestNoSpectralAxis) {
    auto path_string = Hdf5Images() / "10x10x10.hdf5";
    auto loader = carta::FileLoader::GetLoader(path_string);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

    // Set line region [0, 0] to [9, 9]
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    auto csys = frame->CoordinateSystem();
    SetPvCut(region_handler, file_id, region_id, endpoints, csys);

    // Request PV image
    int width(3);
    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width);
    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);

    EXPECT_FALSE(pv_response.success());
    EXPECT_FALSE(pv_response.cancel());
    EXPECT_EQ(pv_image.image.get(), nullptr);
}

TEST_F(PvGeneratorTest, AveragingWidthRange) {
    TestAveragingWidthRange(0, false);
    TestAveragingWidthRange(1, true);
    TestAveragingWidthRange(20, true);
    TestAveragingWidthRange(21, false);
}

TEST_F(PvGeneratorTest, PvImageSpectralRange) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    auto csys = frame->CoordinateSystem();

    // Set line region [0, 0] to [9, 9]
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, csys);

    // Request PV image
    int width(3), z_min(0), z_max(5); // first 6 channels
    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width, z_min, z_max);
    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);

    EXPECT_TRUE(pv_response.success());
    EXPECT_FALSE(pv_response.cancel());
    EXPECT_NE(pv_image.image.get(), nullptr);

    // Check shape
    auto pv_image_shape = pv_image.image->shape();
    EXPECT_EQ(pv_image_shape.size(), 2);
    EXPECT_EQ(pv_image_shape(1), 6); // spectral axis is 6 channels
}

TEST_F(PvGeneratorTest, PvImageSpectralRangeHasSameValues) {
    for (auto& image_path : {FitsImages() / "noise_iquv.fits", Hdf5Images() / "noise_iquv.hdf5"}) { // 10x10x5x4 images
        std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
        carta::RegionHandler region_handler;
        int file_id(0), region_id(-1);
        std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
        SetPvCut(region_handler, file_id, region_id, endpoints, frame->CoordinateSystem());

        auto get_pv_data = [&](int z_min, int z_max) {
            auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, 3, z_min, z_max);
            CARTA::PvResponse pv_response;
            carta::GeneratedImage pv_image;
            region_handler.CalculatePvImage(
                pv_request, frame, [](float progress) {}, pv_response, pv_image);
            EXPECT_TRUE(pv_response.success());
            return pv_image.image->get(true); // without degenerate axes
        };
        auto all_channels = get_pv_data(0, 4);
        auto some_channels = get_pv_data(1, 3);
        ASSERT_EQ(some_channels.shape()(1), 3);
        casacore::IPosition start(2, 0, 1), end(2, all_channels.shape()(0) - 1, 3);
        EXPECT_TRUE(casacore::allNear(some_channels, all_channels(start, end), 1e-5)) << image_path;
    }
}

TEST_F(PvGeneratorTest, PvImageInvalidSpectralRange) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, frame->CoordinateSystem());

    std::vector<std::pair<int, int>> ranges = {{ALL_Z, CURRENT_Z}, {2, ALL_Z}, {0, -1}, {-3, 5}, {0, 10}, {6, 4}};
    for (bool is_preview : {false, true}) {
        for (auto [z_min, z_max] : ranges) {
            auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, 3);
            pv_request.mutable_spectral_range()->set_min(z_min);
            pv_request.mutable_spectral_range()->set_max(z_max);
            if (is_preview) {
                pv_request.mutable_preview_settings()->set_region_id(IMAGE_REGION_ID);
            }
            CARTA::PvResponse pv_response;
            carta::GeneratedImage pv_image;
            region_handler.CalculatePvImage(
                pv_request, frame, [](float) {}, pv_response, pv_image);
            EXPECT_FALSE(pv_response.success()) << z_min << " to " << z_max << (is_preview ? " preview" : "");
            EXPECT_EQ(pv_image.image.get(), nullptr);
            EXPECT_FALSE(pv_response.message().empty());
        }
    }
}

TEST_F(PvGeneratorTest, PvImageReversedAxes) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    auto csys = frame->CoordinateSystem();

    // Set line region [0, 0] to [9, 9]
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, csys);

    // Request PV image
    int width(3), z_min(0), z_max(9); // all channels
    bool reverse(false);
    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width, z_min, z_max, reverse);
    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);
    EXPECT_TRUE(pv_response.success());
    EXPECT_NE(pv_image.image.get(), nullptr);
    auto pv_image_shape = pv_image.image->shape();

    // Request reverse PV image with same cut
    reverse = true;
    pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width, z_min, z_max, reverse);
    CARTA::PvResponse rev_pv_response;
    carta::GeneratedImage rev_pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, rev_pv_response, rev_pv_image);
    EXPECT_TRUE(rev_pv_response.success());
    EXPECT_NE(rev_pv_image.image.get(), nullptr);
    auto rev_pv_image_shape = rev_pv_image.image->shape();

    // Check reversed shape
    EXPECT_EQ(rev_pv_image_shape.size(), pv_image_shape.size());
    EXPECT_EQ(rev_pv_image_shape(0), pv_image_shape(1));
    EXPECT_EQ(rev_pv_image_shape(1), pv_image_shape(0));
}

TEST_F(PvGeneratorTest, PvImageKeep) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    auto csys = frame->CoordinateSystem();

    // Set line region [0, 0] to [9, 9]
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, csys);

    // Request PV image
    int width(3), z_min(0), z_max(9); // all channels
    bool reverse(false), keep(false);
    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width, z_min, z_max, reverse, keep);
    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);

    // Check PV image success and name
    EXPECT_TRUE(pv_response.success());
    EXPECT_TRUE(pv_image.name.find("pv.fits") != std::string::npos);

    // Request PV image for same region, keeping the first
    keep = true;
    pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width, z_min, z_max, reverse, keep);
    CARTA::PvResponse pv_response2;
    carta::GeneratedImage pv_image2;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response2, pv_image2);
    // Check PV image success and name
    EXPECT_TRUE(pv_response2.success());
    EXPECT_TRUE(pv_image2.name.find("pv1.fits") != std::string::npos);

    // Move region and request PV image, replacing previous PV images
    keep = false;
    endpoints = {0.0, 9.0, 9.0, 0.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, csys);
    pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width, z_min, z_max, reverse, keep);
    CARTA::PvResponse pv_response3;
    carta::GeneratedImage pv_image3;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response3, pv_image3);
    // Check PV image success and name
    EXPECT_TRUE(pv_response3.success());
    EXPECT_TRUE(pv_image3.name.find("pv.fits") != std::string::npos);
}

TEST_F(PvGeneratorTest, FitsPvAnnotationLine) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;

    // Set annotation line region [0, 0] to [9, 9]
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    auto csys = frame->CoordinateSystem();
    bool is_annotation(true);
    SetPvCut(region_handler, file_id, region_id, endpoints, csys, is_annotation);

    // Request PV image - should fail
    int width(3), z_min(0), z_max(9); // all channels
    bool reverse(false), keep(false);
    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width, z_min, z_max, reverse, keep);
    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);

    EXPECT_FALSE(pv_response.success());
    EXPECT_FALSE(pv_response.cancel());
    EXPECT_EQ(pv_image.image.get(), nullptr);
}

TEST_F(PvGeneratorTest, FitsPvPolyLine) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    carta::RegionHandler region_handler;

    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 3.0, 6.0, 9.0, 9.0};
    auto csys = frame->CoordinateSystem();
    bool is_annotation(false);
    SetPvCut(region_handler, file_id, region_id, endpoints, csys, is_annotation);

    // Request PV image
    int width(3), z_min(0), z_max(9); // all channels
    bool reverse(false), keep(false);
    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width, z_min, z_max, reverse, keep);
    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);

    EXPECT_TRUE(pv_response.success());
    EXPECT_FALSE(pv_response.cancel());
    EXPECT_NE(pv_image.image.get(), nullptr);
    // Check data
    casacore::Array<float> pv_data;
    pv_image.image->get(pv_data);
    EXPECT_EQ(pv_data.shape().size(), 2);
    EXPECT_EQ(pv_data.shape()(0), 15);
    EXPECT_EQ(pv_data.shape()(1), frame->Depth());

    // AnnPolyline fails
    region_id = -1;
    is_annotation = true;
    SetPvCut(region_handler, file_id, region_id, endpoints, csys, is_annotation);
    pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width, z_min, z_max, reverse, keep);
    CARTA::PvResponse pv_response2;
    carta::GeneratedImage pv_image2;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response2, pv_image2);

    EXPECT_FALSE(pv_response2.success());
    EXPECT_FALSE(pv_response2.cancel());
    EXPECT_EQ(pv_image2.image.get(), nullptr);
}

TEST_F(PvGeneratorTest, PvPreview) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    auto loader = carta::FileLoader::GetLoader(image_path);
    std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));
    auto csys = frame->CoordinateSystem();

    // Set line region [0, 0] to [9, 9]
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, csys);

    // Request PV preview
    int width(3), z_min(0), z_max(9); // all channels
    bool reverse(false);
    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, width, z_min, z_max, reverse);
    auto preview_settings = pv_request.mutable_preview_settings();
    preview_settings->set_preview_id(0);
    preview_settings->set_region_id(-1); // box region for SubImage to fit in memory, not needed
    preview_settings->set_rebin_xy(1);
    preview_settings->set_rebin_z(1);
    preview_settings->set_compression_type(CARTA::CompressionType::ZFP);
    preview_settings->set_image_compression_quality(11);
    preview_settings->set_animation_compression_quality(9);

    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);
    EXPECT_TRUE(pv_response.success());
    EXPECT_FALSE(pv_response.cancel());
    EXPECT_TRUE(pv_response.has_preview_data());
    auto preview_data = pv_response.preview_data();
    EXPECT_EQ(preview_data.preview_id(), 0);
    EXPECT_FALSE(preview_data.has_image_info()); // added afterwards by Session
    EXPECT_FALSE(preview_data.image_data().empty());
    EXPECT_FALSE(preview_data.nan_encodings().empty());
    EXPECT_EQ(preview_data.width(), 13);
    EXPECT_EQ(preview_data.height(), 10);
    EXPECT_EQ(preview_data.compression_type(), CARTA::CompressionType::ZFP);
    EXPECT_EQ(preview_data.compression_quality(), 11);
    EXPECT_TRUE(preview_data.has_histogram_bounds());
    EXPECT_TRUE(preview_data.has_histogram());
}

TEST_F(PvGeneratorTest, StopPvCalcDuringPvCalculations) {
    // PV calculations read and erase their stop flag while other files' calculations are stopped (#1772)
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, frame->CoordinateSystem());

    std::atomic<bool> stop(false);
    int calculations(0), failures(0);
    std::thread calculator([&]() {
        while (!stop || calculations < 3) {
            auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, 1);
            CARTA::PvResponse pv_response;
            carta::GeneratedImage pv_image;
            region_handler.CalculatePvImage(
                pv_request, frame, [](float) {}, pv_response, pv_image);
            failures += !pv_response.success();
            ++calculations;
        }
    });

    // Stop requests for other files must not affect the active calculation.
    std::vector<std::thread> stoppers;
    for (int t = 0; t < 4; ++t) {
        stoppers.emplace_back([&, t]() {
            for (int i = 1; i <= 20000; ++i) {
                region_handler.StopPvCalc(t * 100000 + i);
            }
        });
    }
    for (auto& stopper : stoppers) {
        stopper.join();
    }
    stop = true;
    calculator.join();
    EXPECT_EQ(failures, 0);
}

TEST_F(PvGeneratorTest, StopPvPreviewDuringPvPreviews) {
    // PV previews add and remove their cut and cube while they are stopped (#1772)
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, frame->CoordinateSystem());

    std::atomic<bool> stop(false);
    std::vector<std::thread> threads;
    for (int t = 0; t < 2; ++t) {
        threads.emplace_back([&, t]() {
            for (int round = 0; round < 15; ++round) {
                // Several previews at once, so the maps grow and shrink; distinct spectral ranges avoid sharing one PvPreviewCube
                for (int preview_id = t * 8; preview_id < t * 8 + 8; ++preview_id) {
                    auto pv_request = PvGeneratorTest::PvRequest(file_id, region_id, 1, 0, 9 - t);
                    auto preview_settings = pv_request.mutable_preview_settings();
                    preview_settings->set_preview_id(preview_id);
                    preview_settings->set_region_id(-1);
                    preview_settings->set_rebin_xy(1);
                    preview_settings->set_rebin_z(1);
                    preview_settings->set_compression_type(CARTA::CompressionType::ZFP);
                    preview_settings->set_image_compression_quality(11);
                    preview_settings->set_animation_compression_quality(9);
                    CARTA::PvResponse pv_response;
                    carta::GeneratedImage pv_image;
                    region_handler.CalculatePvImage(
                        pv_request, frame, [](float) {}, pv_response, pv_image);
                }
                for (int preview_id = t * 8; preview_id < t * 8 + 8; ++preview_id) {
                    region_handler.ClosePvPreview(preview_id);
                }
            }
        });
    }
    std::thread stopper([&]() {
        while (!stop) {
            for (int preview_id = 0; preview_id < 16; ++preview_id) {
                region_handler.StopPvPreviewUpdates(preview_id);
                region_handler.StopPvPreview(preview_id);
            }
        }
    });
    for (auto& thread : threads) {
        thread.join();
    }
    stop = true;
    stopper.join();

    // A stopped and closed preview can be created again, with a usable frame.
    auto request = PvRequest(file_id, region_id, 1);
    auto settings = request.mutable_preview_settings();
    settings->set_preview_id(0);
    settings->set_region_id(-1);
    settings->set_rebin_xy(1);
    settings->set_rebin_z(1);
    CARTA::PvResponse response;
    GeneratedImage image;
    EXPECT_TRUE(region_handler.CalculatePvImage(
        request, frame, [](float) {}, response, image));
    EXPECT_FALSE(response.cancel());
    EXPECT_GT(response.preview_data().width(), 0);
}

TEST_F(PvGeneratorTest, UpdatePvPreviewDuringPvPreviews) {
    // UpdatePvPreviewImage() reads _pv_preview_cubes while other previews are added and closed (#1772)
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1), other_region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, frame->CoordinateSystem());
    SetPvCut(region_handler, file_id, other_region_id, endpoints, frame->CoordinateSystem());

    auto make_preview_request = [&](int cut_region_id, int preview_id, int z_max) {
        auto pv_request = PvGeneratorTest::PvRequest(file_id, cut_region_id, 1, 0, z_max);
        auto preview_settings = pv_request.mutable_preview_settings();
        preview_settings->set_preview_id(preview_id);
        preview_settings->set_region_id(-1);
        preview_settings->set_rebin_xy(1);
        preview_settings->set_rebin_z(1);
        preview_settings->set_compression_type(CARTA::CompressionType::ZFP);
        preview_settings->set_image_compression_quality(11);
        preview_settings->set_animation_compression_quality(9);
        return pv_request;
    };

    // Create a persistent preview (preview_id = 0) whose cube stays loaded
    {
        auto pv_request = make_preview_request(region_id, 0, 9);
        CARTA::PvResponse pv_response;
        carta::GeneratedImage pv_image;
        ASSERT_TRUE(region_handler.CalculatePvImage(
            pv_request, frame, [](float) {}, pv_response, pv_image));
    }

    std::atomic<bool> stop(false);
    std::thread churner([&]() {
        for (int round = 0; round < 10; ++round) {
            for (int preview_id = 1; preview_id <= 32; ++preview_id) {
                auto pv_request = make_preview_request(other_region_id, preview_id, 8);
                CARTA::PvResponse pv_response;
                carta::GeneratedImage pv_image;
                region_handler.CalculatePvImage(
                    pv_request, frame, [](float) {}, pv_response, pv_image);
            }
            for (int preview_id = 1; preview_id <= 32; ++preview_id) {
                region_handler.ClosePvPreview(preview_id);
            }
        }
        stop = true;
    });

    int updates(0);
    RegionState updated_state(file_id, CARTA::RegionType::LINE, {Message::Point(0.0, 1.0), Message::Point(9.0, 8.0)}, 0.0);
    while (!stop) {
        EXPECT_TRUE(region_handler.UpdatePvPreviewRegion(region_id, updated_state));
        if (region_handler.UpdatePvPreviewImage(file_id, region_id, true, [](CARTA::PvResponse&, GeneratedImage&) {})) {
            ++updates;
        }
    }
    churner.join();
    EXPECT_GT(updates, 0);
}

TEST_F(PvGeneratorTest, StopPvCalcAtLastProfile) {
    auto frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0");
    carta::RegionHandler region_handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0.0, 0.0, 9.0, 9.0};
    SetPvCut(region_handler, file_id, region_id, endpoints, frame->CoordinateSystem());
    auto request = PvRequest(file_id, region_id, 1);
    CARTA::PvResponse response;
    carta::GeneratedImage image;
    auto stop = [&](float progress) {
        if (progress >= 1.0) {
            region_handler.StopPvCalc(file_id);
        }
    };
    region_handler.CalculatePvImage(request, frame, stop, response, image);
    EXPECT_TRUE(response.cancel());
    EXPECT_FALSE(response.success());

    CARTA::PvResponse retry;
    region_handler.CalculatePvImage(
        request, frame, [](float) {}, retry, image);
    EXPECT_FALSE(retry.cancel());
    EXPECT_TRUE(retry.success());
}

TEST_F(PvGeneratorTest, StopOverlappingPvCalculationsForOneFile) {
    auto frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0");
    carta::RegionHandler handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0, 0, 9, 9};
    SetPvCut(handler, file_id, region_id, endpoints, frame->CoordinateSystem());
    auto request = PvRequest(file_id, region_id, 1);
    request.set_keep(true);
    CARTA::PvResponse first, second, retry;
    GeneratedImage first_image, second_image, retry_image;
    // Hold the first calculation at its final callback until the second has consumed the stop and returned.
    auto overlap = [&](float progress) {
        if (progress == 1.0) {
            handler.CalculatePvImage(
                request, frame, [&](float) { handler.StopPvCalc(file_id); }, second, second_image);
        }
    };
    handler.CalculatePvImage(request, frame, overlap, first, first_image);
    EXPECT_TRUE(second.cancel());
    EXPECT_TRUE(first.cancel());
    EXPECT_FALSE(first.success());
    ASSERT_TRUE(handler.CalculatePvImage(
        request, frame, [](float) {}, retry, retry_image));
    EXPECT_EQ(retry_image.name, "noise_3d_pv.fits");
}

TEST_F(PvGeneratorTest, ClosePreviewWhileSendingUpdate) {
    auto frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0");
    carta::RegionHandler handler;
    int file_id(0), region_id(-1);
    std::vector<float> endpoints = {0, 0, 9, 9};
    SetPvCut(handler, file_id, region_id, endpoints, frame->CoordinateSystem());
    auto request = PvRequest(file_id, region_id, 1);
    auto settings = request.mutable_preview_settings();
    settings->set_preview_id(1);
    settings->set_region_id(-1);
    settings->set_rebin_xy(1);
    settings->set_rebin_z(1);
    CARTA::PvResponse response;
    GeneratedImage image;
    ASSERT_TRUE(handler.CalculatePvImage(
        request, frame, [](float) {}, response, image));
    auto state = handler.GetRegion(region_id)->GetRegionState();
    ASSERT_TRUE(handler.UpdatePvPreviewRegion(region_id, state));

    std::future<void> close;
    auto send = [&](CARTA::PvResponse&, GeneratedImage&) {
        close = std::async(std::launch::async, [&]() { handler.ClosePvPreview(1); });
        EXPECT_EQ(close.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    };
    EXPECT_TRUE(handler.UpdatePvPreviewImage(file_id, region_id, false, send));
    ASSERT_TRUE(close.valid());
    close.get();
    EXPECT_FALSE(handler.UpdatePvPreviewRegion(region_id, state));
}
