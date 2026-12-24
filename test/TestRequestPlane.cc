/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/images/Images/TempImage.h>
#include <gtest/gtest.h>

#include "CommonTestUtilities.h"
#include "Frame/Frame.h"
#include "ImageData/FileLoader.h"
#include "ImageGenerators/ImageGenerator.h"
#include "Region/RegionHandler.h"

using namespace carta;

// The planes to request: a Stokes of the image, and a computed Stokes
static const std::vector<int> REQUESTED_STOKES = {1, CARTA::PolarizationType::Plinear};

// Each test compares two images of the same request, made while the image is on the first plane and while it is on the
// requested plane
class RequestPlaneTest : public ::testing::TestWithParam<std::string> {
public:
    static constexpr int FILE_ID = 0;

    // 10 x 10 pixels, 5 channels, Stokes IQUV
    static std::shared_ptr<Frame> OpenImage(int channel = 0, int stokes = 0) {
        auto path = GetParam() == "hdf5" ? Hdf5Images() / "noise_iquv.hdf5" : FitsImages() / "noise_iquv.fits";
        auto frame = std::make_shared<Frame>(0, FileLoader::GetLoader(path), "0");
        std::string message;
        frame->SetImageChannels(channel, stokes, message);
        EXPECT_TRUE(message.empty()) << message;
        return frame;
    }

    static int SetRegion(
        carta::RegionHandler& handler, std::shared_ptr<Frame> frame, CARTA::RegionType type, std::vector<CARTA::Point> points) {
        int region_id(-1);
        RegionState region_state(FILE_ID, type, points, 0.0);
        EXPECT_TRUE(handler.SetRegion(region_id, region_state, frame->CoordinateSystem()));
        return region_id;
    }

    static std::vector<float> Data(const GeneratedImage& image) {
        std::vector<float> data;
        if (image.image) {
            GetImageData(data, image.image, 0);
        }
        return data;
    }

    static void ExpectSameData(const std::vector<float>& data, const std::vector<float>& expected) {
        ASSERT_FALSE(expected.empty());
        ASSERT_EQ(data.size(), expected.size());
        size_t num_valid(0);
        for (size_t i = 0; i < data.size(); ++i) {
            if (std::isnan(expected[i])) {
                EXPECT_TRUE(std::isnan(data[i]));
            } else {
                EXPECT_FLOAT_EQ(data[i], expected[i]);
                ++num_valid;
            }
        }
        EXPECT_GT(num_valid, 0);
    }

    static std::vector<float> Moment(std::shared_ptr<Frame> frame, int stokes, CARTA::MomentResponse& response) {
        carta::RegionHandler handler;
        int region_id = SetRegion(handler, frame, CARTA::RegionType::RECTANGLE, {Message::Point(4.0, 4.0), Message::Point(6.0, 6.0)});
        // The region handler makes moments of an image only when it has requirements of the region
        CARTA::SetStatsRequirements_StatsConfig config;
        config.set_coordinate("z");
        config.add_stats_types(CARTA::StatsType::NumPixels);
        EXPECT_TRUE(handler.SetStatsRequirements(region_id, FILE_ID, frame, {config}));

        CARTA::MomentRequest request;
        request.set_file_id(FILE_ID);
        request.set_region_id(region_id);
        request.add_moments(CARTA::Moment::INTEGRATED_OF_THE_SPECTRUM);
        request.set_axis(CARTA::MomentAxis::SPECTRAL);
        request.mutable_spectral_range()->set_min(0);
        request.mutable_spectral_range()->set_max(4);
        request.set_stokes(stokes);

        std::vector<GeneratedImage> images;
        handler.CalculateMoments(FILE_ID, region_id, frame, [](float) {}, request, response, images);
        return images.empty() ? std::vector<float>() : Data(images[0]);
    }

    static std::vector<float> Pv(std::shared_ptr<Frame> frame, int stokes, bool is_preview, CARTA::PvResponse& response) {
        carta::RegionHandler handler;
        int region_id = SetRegion(handler, frame, CARTA::RegionType::LINE, {Message::Point(1.0, 1.0), Message::Point(8.0, 8.0)});

        CARTA::PvRequest request;
        request.set_file_id(FILE_ID);
        request.set_region_id(region_id);
        request.set_width(3);
        if (is_preview) {
            auto* settings = request.mutable_preview_settings();
            settings->set_region_id(IMAGE_REGION_ID);
            settings->set_rebin_xy(1);
            settings->set_rebin_z(1);
            settings->set_compression_type(CARTA::CompressionType::NONE);
        }
        request.set_stokes(stokes);

        GeneratedImage image;
        bool success = handler.CalculatePvImage(request, frame, [](float) {}, response, image);
        EXPECT_EQ(success, response.success());
        return Data(image);
    }

    // Image with a Gaussian in the center of each plane, for 2 channels and Stokes IQUV. Each plane has its own amplitude.
    static std::shared_ptr<Frame> OpenGaussianImage(int channel = 0, int stokes = 0) {
        casacore::CoordinateSystem csys = casacore::CoordinateUtil::defaultCoords4D(); // RA, Dec, Stokes, frequency
        auto image = std::make_shared<casacore::TempImage<float>>(casacore::IPosition(4, 32, 32, 4, 2), csys);
        casacore::Array<float> data(image->shape());
        for (int z = 0; z < 2; ++z) {
            for (int s = 0; s < 4; ++s) {
                for (int y = 0; y < 32; ++y) {
                    for (int x = 0; x < 32; ++x) {
                        double r2 = (x - 16) * (x - 16) + (y - 16) * (y - 16);
                        data(casacore::IPosition(4, x, y, s, z)) = GaussianAmplitude(z, s) * std::exp(-4 * std::log(2) * r2 / (8 * 8));
                    }
                }
            }
        }
        image->put(data);

        auto frame = std::make_shared<Frame>(0, FileLoader::GetLoader(image, "gaussian.fits"), "");
        std::string message;
        frame->SetImageChannels(channel, stokes, message);
        EXPECT_TRUE(message.empty()) << message;
        return frame;
    }

    static double GaussianAmplitude(int channel, int stokes) {
        if (stokes == CARTA::PolarizationType::Plinear) {
            return std::hypot(GaussianAmplitude(channel, 1), GaussianAmplitude(channel, 2));
        }
        return 1 + channel + 10 * stokes;
    }

    static CARTA::FittingResponse Fit(std::shared_ptr<Frame> frame, int region_id, int channel, int stokes, std::vector<float>& model) {
        CARTA::FittingRequest request;
        request.set_file_id(FILE_ID);
        request.set_region_id(region_id);
        *request.add_initial_values() = Message::GaussianComponent(Message::DoublePoint(15, 17), 5.0, Message::DoublePoint(7.0, 7.0), 0.0);
        for (bool is_fixed : {false, false, false, false, false, true, true}) { // position angle and background
            request.add_fixed_params(is_fixed);
        }
        request.mutable_fov_info()->set_region_type(CARTA::RegionType::RECTANGLE);
        *request.mutable_fov_info()->add_control_points() = Message::Point(16.0, 16.0);
        *request.mutable_fov_info()->add_control_points() = Message::Point(20.0, 20.0);
        request.set_create_model_image(true);
        request.set_channel(channel);
        request.set_stokes(stokes);

        CARTA::FittingResponse response;
        GeneratedImage model_image, residual_image;
        if (region_id == IMAGE_REGION_ID) {
            frame->FitImage(request, response, model_image, residual_image, [](float) {});
        } else {
            carta::RegionHandler handler;
            handler.FitImage(request, response, frame, model_image, residual_image, [](float) {});
        }
        model = Data(model_image);
        return response;
    }
};

TEST_P(RequestPlaneTest, Moment) {
    CARTA::MomentResponse first_response;
    auto first = Moment(OpenImage(), 0, first_response);

    for (int stokes : REQUESTED_STOKES) {
        CARTA::MomentResponse response, expected_response;
        auto data = Moment(OpenImage(), stokes, response);
        auto expected = Moment(OpenImage(0, stokes), stokes, expected_response);
        ExpectSameData(data, expected);
        EXPECT_NE(data, first);
    }
}

TEST_P(RequestPlaneTest, PvImage) {
    CARTA::PvResponse first_response;
    auto first = Pv(OpenImage(), 0, false, first_response);

    for (int stokes : REQUESTED_STOKES) {
        CARTA::PvResponse response, expected_response;
        auto data = Pv(OpenImage(), stokes, false, response);
        auto expected = Pv(OpenImage(0, stokes), stokes, false, expected_response);
        EXPECT_TRUE(response.success()) << response.message();
        ExpectSameData(data, expected);
        EXPECT_NE(data, first);
    }
}

TEST_P(RequestPlaneTest, PvPreview) {
    CARTA::PvResponse first;
    Pv(OpenImage(), 0, true, first);

    for (int stokes : REQUESTED_STOKES) {
        CARTA::PvResponse response, expected;
        Pv(OpenImage(), stokes, true, response);
        Pv(OpenImage(0, stokes), stokes, true, expected);
        ASSERT_TRUE(response.success()) << response.message();
        ASSERT_FALSE(expected.preview_data().image_data().empty());
        EXPECT_EQ(response.preview_data().image_data(), expected.preview_data().image_data());
        EXPECT_NE(response.preview_data().image_data(), first.preview_data().image_data());
    }
}

TEST_P(RequestPlaneTest, InvalidPlane) {
    CARTA::MomentResponse moment_response;
    EXPECT_TRUE(Moment(OpenImage(), 4, moment_response).empty());
    EXPECT_FALSE(moment_response.success());
    EXPECT_EQ(moment_response.message(), "Stokes 4 is invalid in image");

    for (bool is_preview : {false, true}) {
        CARTA::PvResponse pv_response;
        EXPECT_TRUE(Pv(OpenImage(), 4, is_preview, pv_response).empty());
        EXPECT_FALSE(pv_response.success());
        EXPECT_EQ(pv_response.message(), "Stokes 4 is invalid in image");
    }
}

// An image without Stokes Q and U cannot make the linear polarization
TEST(RequestPlaneComputedStokesTest, MissingComponents) {
    auto open_image = []() { return std::make_shared<Frame>(0, FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0"); };
    int stokes(CARTA::PolarizationType::Plinear);
    const std::string message("Stokes 14 is invalid in image");

    StokesRegion image_region;
    EXPECT_TRUE(open_image()->GetImageRegion(0, AxisRange(0, 1), 0, image_region));
    EXPECT_FALSE(open_image()->GetImageRegion(0, AxisRange(0, 1), stokes, image_region));

    CARTA::MomentResponse moment_response;
    EXPECT_TRUE(RequestPlaneTest::Moment(open_image(), stokes, moment_response).empty());
    EXPECT_EQ(moment_response.message(), message);

    for (bool is_preview : {false, true}) {
        CARTA::PvResponse pv_response;
        EXPECT_TRUE(RequestPlaneTest::Pv(open_image(), stokes, is_preview, pv_response).empty());
        EXPECT_EQ(pv_response.message(), message);
    }

    for (int region_id : {IMAGE_REGION_ID, 0}) {
        std::vector<float> model;
        auto fitting_response = RequestPlaneTest::Fit(open_image(), region_id, 0, stokes, model);
        EXPECT_FALSE(fitting_response.success());
        EXPECT_EQ(fitting_response.message(), "Channel 0 or Stokes 14 is invalid in image");
    }
}

// The computed Stokes depend on the Stokes coordinate, also when the loader has no Stokes values from the header
TEST(RequestPlaneComputedStokesTest, StokesCoordinate) {
    auto csys = casacore::CoordinateUtil::defaultCoords4D(); // RA, Dec, Stokes, frequency
    casacore::Vector<casacore::Int> types(2);
    types(0) = casacore::Stokes::Q;
    types(1) = casacore::Stokes::U;
    csys.replaceCoordinate(casacore::StokesCoordinate(types), csys.findCoordinate(casacore::Coordinate::STOKES));
    auto image = std::make_shared<casacore::TempImage<float>>(casacore::IPosition(4, 4, 4, 2, 2), csys);
    image->set(3.0);
    Frame frame(0, FileLoader::GetLoader(image, "qu.fits"), "");

    for (int stokes : {CARTA::PolarizationType::Plinear, CARTA::PolarizationType::Pangle}) {
        std::string message;
        EXPECT_TRUE(frame.SetImageChannels(0, stokes, message)) << message;
    }
    for (int stokes : {CARTA::PolarizationType::Ptotal, CARTA::PolarizationType::PFtotal, CARTA::PolarizationType::PFlinear}) {
        EXPECT_FALSE(frame.CheckStokes(stokes));
    }
}

// Computed Stokes need an image with four axes
TEST(RequestPlaneComputedStokesTest, ThreeAxes) {
    auto csys = casacore::CoordinateUtil::defaultCoords4D(); // RA, Dec, Stokes, frequency
    csys.removeWorldAxis(3, 0.0);
    auto image = std::make_shared<casacore::TempImage<float>>(casacore::IPosition(3, 4, 4, 4), csys);
    image->set(3.0);
    Frame frame(0, FileLoader::GetLoader(image, "iquv.fits"), "");
    ASSERT_TRUE(frame.IsValid());
    EXPECT_TRUE(frame.CheckStokes(3));
    EXPECT_FALSE(frame.CheckStokes(CARTA::PolarizationType::Plinear));
}

// A moment of the whole image without the components fails, and does not use an image that is not there
TEST(RequestPlaneComputedStokesTest, MomentWithoutImage) {
    Frame frame(0, FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0");
    StokesRegion stokes_region(StokesSource(CARTA::PolarizationType::Plinear, AxisRange(0, 1)), casacore::ImageRegion());
    CARTA::MomentRequest request;
    CARTA::MomentResponse response;
    std::vector<GeneratedImage> images;
    EXPECT_FALSE(frame.CalculateMoments(0, [](float) {}, stokes_region, request, response, images, RegionState()));
    EXPECT_FALSE(response.message().empty());
}

INSTANTIATE_TEST_SUITE_P(FileTypes, RequestPlaneTest, ::testing::Values("fits", "hdf5"));

TEST(RequestPlaneFittingTest, ImageFitting) {
    for (int region_id : {IMAGE_REGION_ID, 0}) { // the whole image, and the field of view
        std::vector<float> model;

        for (int stokes : {0, 1, (int)CARTA::PolarizationType::Plinear}) {
            auto response = RequestPlaneTest::Fit(RequestPlaneTest::OpenGaussianImage(), region_id, 1, stokes, model);
            ASSERT_TRUE(response.success()) << response.message();
            double amplitude = RequestPlaneTest::GaussianAmplitude(1, stokes);
            EXPECT_NEAR(response.result_values(0).amp(), amplitude, 1e-3);
            ASSERT_FALSE(model.empty());
            EXPECT_NEAR(*std::max_element(model.begin(), model.end()), amplitude, 1e-3);
        }

        for (auto [channel, stokes] : {std::pair(0, 4), std::pair(2, 0)}) {
            auto response = RequestPlaneTest::Fit(RequestPlaneTest::OpenGaussianImage(), region_id, channel, stokes, model);
            EXPECT_FALSE(response.success());
            EXPECT_EQ(response.message(), fmt::format("Channel {} or Stokes {} is invalid in image", channel, stokes));
        }
    }
}
