/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gmock/gmock-matchers.h>
#include <gtest/gtest.h>

#include <numeric>

#include <casacore/images/Images/PagedImage.h>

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

    static CARTA::PvRequest PvPreviewRequest(int file_id, int cut_id, int width, int z_max, int rebin_z) {
        auto message = PvRequest(file_id, cut_id, width, 0, z_max);
        auto preview_settings = message.mutable_preview_settings();
        preview_settings->set_preview_id(1);
        preview_settings->set_region_id(IMAGE_REGION_ID);
        preview_settings->set_rebin_xy(1);
        preview_settings->set_rebin_z(rebin_z);
        preview_settings->set_compression_type(CARTA::CompressionType::NONE);
        return message;
    }

    void SetUp() {
        setenv("HDF5_USE_FILE_LOCKING", "FALSE", 0);
    }

    static std::vector<float> GetPreviewValues(
        carta::RegionHandler& region_handler, const CARTA::PvRequest& pv_request, std::shared_ptr<Frame>& frame) {
        CARTA::PvResponse pv_response;
        carta::GeneratedImage pv_image;
        region_handler.CalculatePvImage(pv_request, frame, [](float) {}, pv_response, pv_image);
        EXPECT_TRUE(pv_response.success()) << pv_response.message();
        auto& bytes = pv_response.preview_data().image_data();
        std::vector<float> values(bytes.size() / sizeof(float));
        memcpy(values.data(), bytes.data(), bytes.size());
        return values;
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

    // Each point is the mean of 3 pixels along the line
    FitsDataReader reader(image_path);
    std::vector<float> expected;
    for (hsize_t z = 0; z < frame->Depth(); ++z) {
        auto means = MeansOfThree(reader.ReadRegion({0, 5, z}, {10, 6, z + 1}));
        expected.insert(expected.end(), means.begin() + 1, means.end());
    }

    EXPECT_EQ(pv_data.size(), expected.size());
    EXPECT_THAT(pv_data.tovector(), Pointwise(FloatNear(1e-5), expected));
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

    // Each point is the mean of 3 pixels along the line
    FitsDataReader reader(image_path);
    std::vector<float> expected;
    for (hsize_t z = 0; z < frame->Depth(); ++z) {
        auto means = MeansOfThree(reader.ReadRegion({5, 0, z}, {6, 10, z + 1}));
        expected.insert(expected.end(), means.begin() + 1, means.end());
    }

    EXPECT_EQ(pv_data.size(), expected.size());
    EXPECT_THAT(pv_data.tovector(), Pointwise(FloatNear(1e-5), expected));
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
            region_handler.CalculatePvImage(pv_request, frame, [](float progress) {}, pv_response, pv_image);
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
            region_handler.CalculatePvImage(pv_request, frame, [](float) {}, pv_response, pv_image);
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

TEST_F(PvGeneratorTest, PreviewWidthIsInSourcePixels) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
    carta::RegionHandler region_handler;
    int region_id(-1);
    std::vector<float> endpoints = {8.0, 4.0, 0.0, 4.0}; // from [4, 2] to [0, 2] in the rebinned image
    SetPvCut(region_handler, 0, region_id, endpoints, frame->CoordinateSystem());

    // The nearest odd width in an image rebinned by 2 is 1 pixel
    auto pv_request = PvGeneratorTest::PvRequest(0, region_id, 3);
    auto preview_settings = pv_request.mutable_preview_settings();
    preview_settings->set_preview_id(0);
    preview_settings->set_region_id(IMAGE_REGION_ID);
    preview_settings->set_rebin_xy(2);
    preview_settings->set_rebin_z(1);
    preview_settings->set_compression_type(CARTA::CompressionType::NONE);

    auto progress_callback = [&](float progress) {};
    CARTA::PvResponse pv_response;
    carta::GeneratedImage pv_image;
    ASSERT_TRUE(region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image));
    auto& bytes = pv_response.preview_data().image_data();
    std::vector<float> values(bytes.size() / sizeof(float));
    memcpy(values.data(), bytes.data(), bytes.size());

    values.resize(5); // first channel

    // Means of 2 x 2 pixels in y = 4 and 5
    FitsDataReader reader(image_path);
    auto rows = reader.ReadRegion({0, 4, 0}, {10, 6, 1});
    std::vector<float> expected;
    for (size_t i = 0; i < 10; i += 2) {
        expected.push_back((rows[i] + rows[i + 1] + rows[i + 10] + rows[i + 11]) / 4.0f);
    }
    CmpVectors<float>(values, MeansOfThree(expected), 1e-5);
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
    EXPECT_EQ(pv_image.name, "noise_3d_pv_preview.fits");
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

TEST_F(PvGeneratorTest, PvPreviewRegionSwitchedToMatchedImage) {
    // Same field, but the second image has a stokes axis
    std::vector<std::shared_ptr<Frame>> frames;
    for (auto name : {"noise_3d.fits", "noise_4d.fits"}) {
        frames.push_back(std::make_shared<Frame>(0, FileLoader::GetLoader(FitsImages() / name), "0"));
    }

    // Preview each image in turn with the same preview ID, and return the last response
    auto get_preview = [&](const std::vector<int>& file_ids) {
        carta::RegionHandler region_handler;
        int cut_id(-1), box_id(-1);
        auto csys = frames[0]->CoordinateSystem();
        std::vector<float> endpoints = {3.0, 5.0, 7.0, 5.0};
        SetPvCut(region_handler, 0, cut_id, endpoints, csys);
        RegionState box_state(0, CARTA::RegionType::RECTANGLE, {Message::Point(5.0, 5.0), Message::Point(6.0, 4.0)}, 0.0);
        region_handler.SetRegion(box_id, box_state, csys);

        CARTA::PvResponse pv_response;
        for (auto file_id : file_ids) {
            auto pv_request = PvGeneratorTest::PvRequest(file_id, cut_id, 1, 0, 4);
            auto preview_settings = pv_request.mutable_preview_settings();
            preview_settings->set_preview_id(1);
            preview_settings->set_region_id(box_id);
            preview_settings->set_compression_type(CARTA::CompressionType::NONE);
            carta::GeneratedImage pv_image;
            region_handler.CalculatePvImage(pv_request, frames[file_id], [](float) {}, pv_response, pv_image);
            EXPECT_TRUE(pv_response.success()) << pv_response.message();
        }
        return pv_response;
    };

    auto expected = get_preview({1});
    auto switched = get_preview({0, 1});
    EXPECT_FALSE(expected.preview_data().image_data().empty());
    EXPECT_EQ(switched.preview_data().image_data(), expected.preview_data().image_data());
}

TEST_F(PvGeneratorTest, PvPreviewRegionOnePixelWideOrHigh) {
    auto image_path = FitsImages() / "noise_3d.fits"; // 10x10x10 image
    std::shared_ptr<Frame> frame(new Frame(0, carta::FileLoader::GetLoader(image_path), "0"));
    auto csys = frame->CoordinateSystem();

    auto get_preview = [&](std::vector<float> endpoints, float region_width, float region_height) {
        carta::RegionHandler region_handler;
        int file_id(0), cut_id(-1), preview_region_id(-1);
        SetPvCut(region_handler, file_id, cut_id, endpoints, csys);
        RegionState preview_region(
            file_id, CARTA::RegionType::RECTANGLE, {Message::Point(5, 5), Message::Point(region_width, region_height)}, 0.0);
        region_handler.SetRegion(preview_region_id, preview_region, csys);

        auto pv_request = PvGeneratorTest::PvRequest(file_id, cut_id, 1, 0, 9);
        auto preview_settings = pv_request.mutable_preview_settings();
        preview_settings->set_region_id(preview_region_id);
        preview_settings->set_rebin_xy(1);
        preview_settings->set_rebin_z(1);
        preview_settings->set_compression_type(CARTA::CompressionType::NONE);

        auto progress_callback = [&](float progress) {};
        CARTA::PvResponse pv_response;
        carta::GeneratedImage pv_image;
        region_handler.CalculatePvImage(pv_request, frame, progress_callback, pv_response, pv_image);
        EXPECT_TRUE(pv_response.success());
        return pv_response.preview_data().image_data();
    };

    // A region that only just contains the cut gives the same preview as a wider one
    std::vector<float> vertical_cut = {5, 2, 5, 8};
    auto expected_vertical = get_preview(vertical_cut, 3, 9);
    EXPECT_FALSE(expected_vertical.empty());
    EXPECT_TRUE(get_preview(vertical_cut, 1, 9) == expected_vertical);

    std::vector<float> horizontal_cut = {2, 5, 8, 5};
    auto expected_horizontal = get_preview(horizontal_cut, 9, 3);
    EXPECT_FALSE(expected_horizontal.empty());
    EXPECT_TRUE(get_preview(horizontal_cut, 9, 1) == expected_horizontal);
}

TEST_F(PvGeneratorTest, PvPreviewOfCutOffFileFails) {
    auto path = TestRoot() / "data" / "generated" / "cut_off_preview.fits";

    for (int rebin_z : {1, 2}) {
        fs::copy_file(FitsImages() / "noise_3d.fits", path, fs::copy_options::overwrite_existing); // 10x10x10 image
        std::shared_ptr<Frame> frame(new Frame(0, FileLoader::GetLoader(path), "0"));
        carta::RegionHandler region_handler;
        int cut_id(-1);
        std::vector<float> endpoints = {2.0, 5.0, 7.0, 5.0};
        SetPvCut(region_handler, 0, cut_id, endpoints, frame->CoordinateSystem());

        // Cut off the file while it is open
        fs::resize_file(path, fs::file_size(path) - 2880);
        frame->CloseImage();

        auto pv_request = PvPreviewRequest(0, cut_id, 1, 9, rebin_z);
        for (int i = 0; i < 2; ++i) { // the second request must not find a blank preview
            CARTA::PvResponse pv_response;
            carta::GeneratedImage pv_image;
            region_handler.CalculatePvImage(pv_request, frame, [](float) {}, pv_response, pv_image);
            EXPECT_FALSE(pv_response.success());
            EXPECT_FALSE(pv_response.cancel());
            EXPECT_FALSE(pv_response.message().empty());
        }
    }
}

TEST_F(PvGeneratorTest, PvPreviewOfCutOnMatchedImage) {
    // Two images of the same sky with the square of the row number in every pixel. Pixel (4, 3) of the first is at (20, 24) in the second,
    // which has pixels of a quarter of the width and half the height.
    std::vector<std::shared_ptr<Frame>> frames;
    for (int i = 0; i < 2; ++i) {
        std::shared_ptr<casacore::ImageInterface<float>> source;
        ASSERT_TRUE(OpenImage(source, FitsImages() / "noise_3d.fits")); // 10x10x10 image
        auto csys = source->coordinates();
        casacore::Vector<casacore::Double> pixel(3, 0.0), increment(csys.increment().copy());
        pixel(0) = i ? 20 : 4;
        pixel(1) = i ? 24 : 3;
        increment(0) /= i ? 4 : 1;
        increment(1) /= i ? 2 : 1;
        csys.setReferencePixel(pixel);
        csys.setIncrement(increment);

        auto path = TestRoot() / "data" / "generated" / fmt::format("matched_preview_{}.image", i);
        {
            int size = i ? 40 : 10;
            casacore::PagedImage<float> image(casacore::IPosition(3, size, size, 10), csys, path.string());
            for (int y = 0; y < size; ++y) {
                image.putSlice(casacore::Array<float>(casacore::IPosition(3, size, 1, 10), float(y * y)), casacore::IPosition(3, 0, y, 0));
            }
        }
        frames.push_back(std::make_shared<Frame>(0, FileLoader::GetLoader(path), "0"));
    }

    // Preview of the second image, cut along row 3 of the first. The width of 3 pixels is 6 there, so it averages 7 rows.
    carta::RegionHandler region_handler;
    int cut_id(-1);
    std::vector<float> endpoints = {6.0, 3.0, 2.0, 3.0};
    SetPvCut(region_handler, 0, cut_id, endpoints, frames[0]->CoordinateSystem());
    auto wide_values = GetPreviewValues(region_handler, PvPreviewRequest(1, cut_id, 20, 3, 1), frames[1]); // 40 pixels there
    EXPECT_FALSE(wide_values.empty());
    auto values = GetPreviewValues(region_handler, PvPreviewRequest(1, cut_id, 3, 3, 1), frames[1]);
    ASSERT_FALSE(values.empty());
    for (auto value : values) {
        EXPECT_NEAR(value, 24 * 24 + 4, 1e-2);
    }

    // Moved to row 5
    RegionState moved_state(0, CARTA::RegionType::LINE, {Message::Point(6.0, 5.0), Message::Point(2.0, 5.0)}, 0.0);
    EXPECT_TRUE(region_handler.UpdatePvPreviewRegion(cut_id, moved_state));
    bool updated(false);
    region_handler.UpdatePvPreviewImage(1, cut_id, false, [&](CARTA::PvResponse& pv_response, carta::GeneratedImage&) {
        updated = pv_response.success();
        auto& bytes = pv_response.preview_data().image_data();
        std::vector<float> moved_values(bytes.size() / sizeof(float));
        memcpy(moved_values.data(), bytes.data(), bytes.size());
        ASSERT_EQ(moved_values.size(), values.size());
        for (auto value : moved_values) {
            EXPECT_NEAR(value, 28 * 28 + 4, 1e-2);
        }
    });
    EXPECT_TRUE(updated);
}

TEST_F(PvGeneratorTest, PvPreviewHidesMaskedPixels) {
    // CASA image with the channel number in every pixel. The mask hides x = 3 to 6, and all of channel 1.
    auto path = TestRoot() / "data" / "generated" / "masked_preview.image";
    {
        std::shared_ptr<casacore::ImageInterface<float>> source;
        ASSERT_TRUE(OpenImage(source, FitsImages() / "noise_3d.fits")); // 10x10x10 image
        casacore::PagedImage<float> image(source->shape(), source->coordinates(), path.string());
        image.makeMask("mask0", true, true);
        casacore::Array<bool> mask(image.shape(), true);
        for (int z = 0; z < 10; ++z) {
            casacore::IPosition start(3, 0, 0, z);
            image.putSlice(casacore::Array<float>(casacore::IPosition(3, 10, 10, 1), float(z)), start);
            mask(start, casacore::IPosition(3, 9, 9, z)) = (z != 1);
        }
        mask(casacore::IPosition(3, 3, 0, 0), casacore::IPosition(3, 6, 9, 9)) = false;
        image.pixelMask().put(mask);
    }
    std::shared_ptr<Frame> frame(new Frame(0, FileLoader::GetLoader(path), "0"));
    carta::RegionHandler region_handler;
    int cut_id(-1);
    std::vector<float> endpoints = {7.0, 5.0, 2.0, 5.0};
    SetPvCut(region_handler, 0, cut_id, endpoints, frame->CoordinateSystem());

    auto values = GetPreviewValues(region_handler, PvPreviewRequest(0, cut_id, 1, 3, 1), frame);
    ASSERT_EQ(values.size(), 5 * 4);
    auto rebinned_values = GetPreviewValues(region_handler, PvPreviewRequest(0, cut_id, 1, 3, 2), frame);
    ASSERT_EQ(rebinned_values.size(), 5 * 2);

    for (int x = 0; x < 5; ++x) {
        bool masked(x == 2);
        for (int z = 0; z < 4; ++z) {
            CmpValues(values[z * 5 + x], masked || z == 1 ? FLOAT_NAN : z);
        }
        CmpValues(rebinned_values[x], masked ? FLOAT_NAN : 0.0f); // channel 1 is left out of the mean
        CmpValues(rebinned_values[5 + x], masked ? FLOAT_NAN : 2.5f);
    }

    // The histogram leaves out blank pixels, also if the preview is compressed
    for (auto compression : {CARTA::CompressionType::NONE, CARTA::CompressionType::ZFP}) {
        auto pv_request = PvPreviewRequest(0, cut_id, 1, 3, 1);
        pv_request.mutable_preview_settings()->set_compression_type(compression);
        pv_request.mutable_preview_settings()->set_image_compression_quality(11);
        CARTA::PvResponse pv_response;
        carta::GeneratedImage pv_image;
        region_handler.CalculatePvImage(pv_request, frame, [](float) {}, pv_response, pv_image);
        auto& bins = pv_response.preview_data().histogram().bins();
        EXPECT_EQ(std::accumulate(bins.begin(), bins.end(), 0), 4 * 3); // 4 positions, 3 channels
    }
}

TEST_F(PvGeneratorTest, PvPreviewOfOtherAxisOrders) {
    // The first two axes are shown as x and y, also if one of them is frequency. Pixels have the value 100 z + x.
    for (auto order : {casacore::IPosition(3, 2, 0, 1), casacore::IPosition(3, 0, 2, 1)}) { // FREQ, RA, DEC and RA, FREQ, DEC
        SCOPED_TRACE(order.toString());
        auto path = TestRoot() / "data" / "generated" / fmt::format("preview_axes_{}.image", order[0]);
        {
            std::shared_ptr<casacore::ImageInterface<float>> source;
            ASSERT_TRUE(OpenImage(source, FitsImages() / "noise_3d.fits")); // RA, DEC, FREQ
            auto csys = source->coordinates();
            casacore::Vector<casacore::Int> axes(order.asVector());
            csys.transpose(axes, axes);
            casacore::PagedImage<float> image(casacore::IPosition(3, 12, 10, 8), csys, path.string());
            for (int z = 0; z < 8; ++z) {
                for (int x = 0; x < 12; ++x) {
                    image.putSlice(
                        casacore::Array<float>(casacore::IPosition(3, 1, 10, 1), 100.0f * z + x), casacore::IPosition(3, x, 0, z));
                }
            }
        }
        std::shared_ptr<Frame> frame(new Frame(0, FileLoader::GetLoader(path), "0"));
        carta::RegionHandler region_handler;
        int cut_id(-1);
        std::vector<float> endpoints = {8.0, 5.0, 2.0, 5.0};
        SetPvCut(region_handler, 0, cut_id, endpoints, frame->CoordinateSystem());

        // The preview has the values of the full PV image
        CARTA::PvResponse pv_response;
        carta::GeneratedImage pv_image;
        ASSERT_TRUE(region_handler.CalculatePvImage(PvRequest(0, cut_id, 1, 0, 7), frame, [](float) {}, pv_response, pv_image));
        auto expected = pv_image.image->get().tovector();
        ASSERT_EQ(expected.size() % 8, 0);
        size_t width = expected.size() / 8;
        EXPECT_GT(width, 4);
        CmpVectors<float>(GetPreviewValues(region_handler, PvPreviewRequest(0, cut_id, 1, 7, 1), frame), expected, 1e-3);

        std::vector<float> expected_rebin_z;
        for (int z = 0; z < 8; z += 2) {
            for (size_t x = 0; x < width; ++x) {
                expected_rebin_z.push_back((expected[z * width + x] + expected[(z + 1) * width + x]) / 2);
            }
        }
        CmpVectors<float>(GetPreviewValues(region_handler, PvPreviewRequest(0, cut_id, 1, 7, 2), frame), expected_rebin_z, 1e-3);

        auto rebin_xy_request = PvPreviewRequest(0, cut_id, 1, 7, 1);
        rebin_xy_request.mutable_preview_settings()->set_rebin_xy(2);
        auto rebin_xy_values = GetPreviewValues(region_handler, rebin_xy_request, frame);
        ASSERT_FALSE(rebin_xy_values.empty());
        ASSERT_EQ(rebin_xy_values.size() % 8, 0);
        width = rebin_xy_values.size() / 8;
        for (size_t i = 0; i < rebin_xy_values.size(); ++i) {
            EXPECT_EQ(std::floor(rebin_xy_values[i] / 100), i / width);
        }
    }
}

TEST_F(PvGeneratorTest, PvPreviewLastChannelsDoNotFillBin) {
    std::shared_ptr<Frame> frame(new Frame(0, FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0")); // 10x10x10 image
    carta::RegionHandler region_handler;
    int cut_id(-1);
    std::vector<float> endpoints = {7.0, 5.0, 2.0, 5.0};
    SetPvCut(region_handler, 0, cut_id, endpoints, frame->CoordinateSystem());

    const int rebin_z(4);
    for (int num_channels : {10, 3}) {
        SCOPED_TRACE(num_channels);
        auto values = GetPreviewValues(region_handler, PvPreviewRequest(0, cut_id, 1, num_channels - 1, 1), frame);
        auto rebinned_values = GetPreviewValues(region_handler, PvPreviewRequest(0, cut_id, 1, num_channels - 1, rebin_z), frame);
        ASSERT_FALSE(values.empty());

        // Means of the channels that are left
        size_t width = values.size() / num_channels;
        std::vector<float> expected;
        for (int start = 0; start < num_channels; start += rebin_z) {
            int end = std::min(start + rebin_z, num_channels);
            for (size_t x = 0; x < width; ++x) {
                float sum(0);
                for (int z = start; z < end; ++z) {
                    sum += values[z * width + x];
                }
                expected.push_back(sum / (end - start));
            }
        }
        CmpVectors<float>(rebinned_values, expected, 1e-5);
    }
}
