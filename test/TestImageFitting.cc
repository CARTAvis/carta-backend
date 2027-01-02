/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#define SQ_FWHM_TO_SIGMA 1 / 8 / log(2)
#define DEG_TO_RAD M_PI / 180.0

#include <gtest/gtest.h>

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/images/Images/TempImage.h>

#include "Frame/Frame.h"
#include "ImageData/FileLoader.h"
#include "ImageFitting/ImageFitter.h"
#include "Logger/Logger.h"
#include "Region/RegionHandler.h"

#include "CommonTestUtilities.h"

// Allows testing of protected methods in Frame without polluting the original class
class TestFrame : public Frame {
public:
    TestFrame(uint32_t session_id, std::shared_ptr<carta::FileLoader> loader, const std::string& hdu, int default_z = DEFAULT_Z)
        : Frame(session_id, loader, hdu, default_z) {}
    float* GetImageCacheData() {
        return _image_cache.get();
    };
    FRIEND_TEST(ImageFittingTest, OneComponentFitting);
    FRIEND_TEST(ImageFittingTest, ThreeComponentFitting);
};

class ImageFittingTest : public ::testing::Test {
public:
    void SetInitialValues(std::vector<float> gaussian_model) {
        _initial_values = {};
        for (size_t i = 0; i < gaussian_model[0]; i++) {
            auto center = Message::DoublePoint(gaussian_model[6 * i + 1], gaussian_model[6 * i + 2]);
            double amp = gaussian_model[6 * i + 3];
            auto fwhm = Message::DoublePoint(gaussian_model[6 * i + 4], gaussian_model[6 * i + 5]);
            double pa = gaussian_model[6 * i + 6];
            _initial_values.push_back(Message::GaussianComponent(center, amp, fwhm, pa));
        }
    }

    void SetFixedParams(std::vector<bool> fixed_params) {
        _fixed_params = fixed_params;
    }

    void SetFov(CARTA::RegionType region_type, std::vector<float> control_points, float rotation) {
        _fov_info.set_region_type(region_type);
        for (size_t i = 0; i < control_points.size() / 2; i++) {
            auto* control_point = _fov_info.add_control_points();
            control_point->set_x(control_points[i * 2]);
            control_point->set_y(control_points[i * 2 + 1]);
        }
        _fov_info.set_rotation(rotation);
    }

    void FitImage(fs::path file_path, std::string failed_message = "") {
        auto loader = carta::FileLoader::GetLoader(file_path);
        std::unique_ptr<TestFrame> frame(new TestFrame(0, loader, "0"));

        CARTA::FittingResponse fitting_response;
        std::unique_ptr<carta::ImageFitter> image_fitter(new carta::ImageFitter());
        auto progress_callback = [&](float progress) {};
        bool success = image_fitter->FitImage(frame->Width(), frame->Height(), frame->GetImageCacheData(), 0.0, "", _initial_values,
            _fixed_params, 0.0, CARTA::FittingSolverType::Cholesky, true, true, fitting_response, progress_callback);

        CompareResults(fitting_response, success, failed_message);

        if (failed_message.length() == 0) {
            GeneratedImage model_image;
            GeneratedImage residual_image;
            int file_id(0);
            StokesRegion output_stokes_region;
            frame->GetImageRegion(file_id, AxisRange(frame->CurrentZ()), frame->CurrentStokes(), output_stokes_region);
            casa::SPIIF image(loader->GetStokesImage(output_stokes_region.stokes_source));
            success = image_fitter->GetGeneratedImages(
                image, output_stokes_region.image_region, frame->GetFileName(), model_image, residual_image, fitting_response);

            EXPECT_TRUE(success);
            CompareImageResults(model_image, residual_image, fitting_response, frame->GetFileName(), frame->GetImageCacheData());
        }
    }

    CARTA::FittingResponse FitImageWithBeam(fs::path file_path, double beam_size, std::string unit) {
        auto loader = carta::FileLoader::GetLoader(file_path);
        TestFrame frame(0, loader, "0");

        CARTA::FittingResponse fitting_response;
        carta::ImageFitter image_fitter;
        EXPECT_TRUE(image_fitter.FitImage(frame.Width(), frame.Height(), frame.GetImageCacheData(), beam_size, unit, _initial_values,
            _fixed_params, 0.0, CARTA::FittingSolverType::Cholesky, false, false, fitting_response, [](float) {}));
        return fitting_response;
    }

    void FitImageWithFov(fs::path file_path, int region_id, std::string failed_message = "") {
        auto loader = carta::FileLoader::GetLoader(file_path);
        std::shared_ptr<Frame> frame(new Frame(0, loader, "0"));

        // TODO: avoid using higher level function region_handler.FitImage
        CARTA::FittingRequest fitting_request;
        fitting_request.set_file_id(0);
        fitting_request.set_region_id(region_id);
        for (size_t i = 0; i < _initial_values.size(); i++) {
            *fitting_request.add_initial_values() = _initial_values[i];
        }
        for (size_t i = 0; i < _fixed_params.size(); i++) {
            fitting_request.add_fixed_params(_fixed_params[i]);
        }
        *fitting_request.mutable_fov_info() = _fov_info;

        CARTA::FittingResponse fitting_response;
        carta::RegionHandler region_handler;
        GeneratedImage model_image;
        GeneratedImage residual_image;
        auto progress_callback = [&](float progress) {};
        bool success = region_handler.FitImage(fitting_request, fitting_response, frame, model_image, residual_image, progress_callback);

        // TODO: test generated model/residual images
        CompareResults(fitting_response, success, failed_message);
    }

    // Expects components in ascending order of the center x
    void FitWithGeneratedInitialValues(const std::vector<CARTA::GaussianComponent>& expected, float first_pixel) {
        std::vector<float> image = Gaussian(expected);
        image[0] = first_pixel;

        double nan = std::numeric_limits<double>::quiet_NaN();
        auto nan_point = Message::DoublePoint(nan, nan);
        std::vector<CARTA::GaussianComponent> initial_values(expected.size(), Message::GaussianComponent(nan_point, nan, nan_point, nan));
        std::vector<bool> fixed_params(6 * expected.size(), false);
        fixed_params.push_back(true);

        CARTA::FittingResponse fitting_response;
        carta::ImageFitter image_fitter;
        EXPECT_TRUE(image_fitter.FitImage(128, 128, image.data(), 0.0, "", initial_values, fixed_params, 0.0,
            CARTA::FittingSolverType::Cholesky, false, false, fitting_response, [](float progress) {}));

        std::vector<CARTA::GaussianComponent> results(fitting_response.result_values().begin(), fitting_response.result_values().end());
        ASSERT_EQ(results.size(), expected.size());
        std::sort(results.begin(), results.end(), [](const auto& a, const auto& b) { return a.center().x() < b.center().x(); });
        for (size_t i = 0; i < expected.size(); i++) {
            EXPECT_NEAR(results[i].center().x(), expected[i].center().x(), 0.1);
            EXPECT_NEAR(results[i].center().y(), expected[i].center().y(), 0.1);
            EXPECT_NEAR(results[i].amp(), expected[i].amp(), 0.1);
        }
    }

private:
    std::vector<CARTA::GaussianComponent> _initial_values;
    std::vector<bool> _fixed_params;
    CARTA::RegionInfo _fov_info;

    void CompareResults(const CARTA::FittingResponse fitting_response, const bool success, const std::string failed_message) {
        if (failed_message.length() == 0) {
            EXPECT_TRUE(success);
            EXPECT_TRUE(fitting_response.success());
            for (size_t i = 0; i < _initial_values.size(); i++) {
                CARTA::GaussianComponent component = fitting_response.result_values(i);
                EXPECT_EQ(std::round(component.center().x()), _initial_values[i].center().x());
                EXPECT_EQ(std::round(component.center().y()), _initial_values[i].center().y());
                EXPECT_EQ(std::round(component.amp()), _initial_values[i].amp());
                EXPECT_EQ(std::round(component.fwhm().x()), _initial_values[i].fwhm().x());
                EXPECT_EQ(std::round(component.fwhm().y()), _initial_values[i].fwhm().y());
                EXPECT_EQ(std::round(component.pa()), _initial_values[i].pa());
            }
            EXPECT_EQ(std::round(fitting_response.offset_value()), 0);
        } else {
            EXPECT_FALSE(success);
            EXPECT_FALSE(fitting_response.success());
            EXPECT_EQ(fitting_response.message(), failed_message);
        }
    }

    void CompareImageResults(const GeneratedImage model_image, const GeneratedImage residual_image,
        const CARTA::FittingResponse fitting_response, const std::string file_path, float* image) {
        std::string filename = file_path.substr(file_path.rfind('/') + 1);
        std::vector<float> model_data;
        GetImageData(model_data, model_image.image, 0);
        std::vector<float> residual_data;
        GetImageData(residual_data, residual_image.image, 0);
        std::vector<CARTA::GaussianComponent> result_values(
            fitting_response.result_values().begin(), fitting_response.result_values().end());
        std::vector<float> expect_model_data = Gaussian(result_values, fitting_response.offset_value());

        EXPECT_EQ(model_image.name, filename.substr(0, filename.length() - 5) + "_model.fits");
        EXPECT_EQ(model_data.size(), 128 * 128);
        for (size_t i = 0; i < model_data.size(); i++) {
            EXPECT_NEAR(model_data[i], expect_model_data[i], 1e-6);
        }

        EXPECT_EQ(residual_image.name, filename.substr(0, filename.length() - 5) + "_residual.fits");
        EXPECT_EQ(residual_data.size(), 128 * 128);
        for (size_t i = 0; i < residual_data.size(); i++) {
            EXPECT_NEAR(residual_data[i], image[i] - expect_model_data[i], 1e-6);
        }
    }

protected:
    static std::vector<float> Gaussian(const std::vector<CARTA::GaussianComponent>& result_values, double offset = 0.0) {
        std::vector<float> result(128 * 128, offset);
        size_t n = result_values.size();
        for (size_t k = 0; k < n; k++) {
            CARTA::GaussianComponent component = result_values[k];
            double center_x = component.center().x();
            double center_y = component.center().y();
            double amp = component.amp();
            double fwhm_x = component.fwhm().x();
            double fwhm_y = component.fwhm().y();
            double pa = component.pa();

            const double dbl_sq_std_x = 2 * fwhm_x * fwhm_x * SQ_FWHM_TO_SIGMA;
            const double dbl_sq_std_y = 2 * fwhm_y * fwhm_y * SQ_FWHM_TO_SIGMA;
            const double theta_radian = (pa - 90.0) * DEG_TO_RAD; // counterclockwise rotation
            const double a = cos(theta_radian) * cos(theta_radian) / dbl_sq_std_x + sin(theta_radian) * sin(theta_radian) / dbl_sq_std_y;
            const double dbl_b = 2 * (sin(2 * theta_radian) / (2 * dbl_sq_std_x) - sin(2 * theta_radian) / (2 * dbl_sq_std_y));
            const double c = sin(theta_radian) * sin(theta_radian) / dbl_sq_std_x + cos(theta_radian) * cos(theta_radian) / dbl_sq_std_y;

            for (size_t i = 0; i < 128; i++) {
                for (size_t j = 0; j < 128; j++) {
                    double dx = i - center_x;
                    double dy = j - center_y;
                    result[j * 128 + i] += amp * exp(-(a * dx * dx + dbl_b * dx * dy + c * dy * dy));
                }
            }
        }
        return result;
    }
};

TEST_F(ImageFittingTest, OneComponentFitting) {
    auto path = FitsImages() / "128_128_gaussian_model_one_component.fits";
    std::vector<float> gaussian_model = {1, 64, 64, 20, 20, 10, 135};
    std::vector<bool> fixed_params(6, false);
    fixed_params.push_back(true);
    SetInitialValues(gaussian_model);
    SetFixedParams(fixed_params);
    FitImage(path);

    std::vector<float> bad_inital = {1, 64, 64, 20, 0, 0, 135};
    SetInitialValues(bad_inital);
    FitImage(path, "fit did not converge");
}

TEST_F(ImageFittingTest, ThreeComponentFitting) {
    auto file_path = FitsImages() / "128_128_gaussian_model_three_components.fits";
    std::vector<float> gaussian_model = {3, 64, 64, 20, 20, 10, 210, 32, 32, 20, 20, 10, 210, 96, 96, 20, 20, 10, 210};
    std::vector<bool> fixed_params(18, false);
    fixed_params.push_back(true);
    SetInitialValues(gaussian_model);
    SetFixedParams(fixed_params);
    FitImage(file_path);

    std::vector<float> bad_inital = {3, 64, 64, 20, 20, 10, 210, 64, 64, 20, 20, 10, 210, 96, 96, 20, 0, 0, 210};
    SetInitialValues(bad_inital);
    FitImage(file_path, "fit did not converge");
}

TEST_F(ImageFittingTest, FitIgnoresBlankAndInfinitePixels) {
    auto fwhm = Message::DoublePoint(8, 8);
    std::vector<CARTA::GaussianComponent> sources = {Message::GaussianComponent(Message::DoublePoint(45, 50), 1, fwhm, 0),
        Message::GaussianComponent(Message::DoublePoint(62, 88), 1, fwhm, 0),
        Message::GaussianComponent(Message::DoublePoint(85, 55), 1, fwhm, 0)};
    const float infinity = std::numeric_limits<float>::infinity();
    for (float pixel : {std::numeric_limits<float>::quiet_NaN(), infinity, -infinity}) {
        SCOPED_TRACE(pixel);
        FitWithGeneratedInitialValues(sources, pixel);
    }
}

TEST_F(ImageFittingTest, MostPixelsWithSameValue) {
    // A source with noise in the middle, and one value or blank pixels around it
    auto fit = [](float surroundings, CARTA::FittingResponse& response) {
        std::vector<float> image = Gaussian({Message::GaussianComponent(Message::DoublePoint(63, 61), 1, Message::DoublePoint(12, 8), 0)});
        for (int i = 0; i < image.size(); ++i) {
            const bool observed = abs(i % 128 - 63) <= 30 && abs(i / 128 - 63) <= 30;
            image[i] = observed ? image[i] + 0.01 * sin(double(i) * i) : surroundings;
        }
        std::vector<CARTA::GaussianComponent> initial_values = {
            Message::GaussianComponent(Message::DoublePoint(62, 62), 0.9, Message::DoublePoint(13, 7), 5)};
        carta::ImageFitter image_fitter;
        return image_fitter.FitImage(128, 128, image.data(), 0.0, "", initial_values, {false, false, false, false, false, false, true}, 0.0,
            CARTA::FittingSolverType::Cholesky, false, false, response, [](float) {});
    };

    CARTA::FittingResponse blank, zero;
    ASSERT_TRUE(fit(std::numeric_limits<float>::quiet_NaN(), blank));
    ASSERT_TRUE(fit(0, zero)) << zero.message();
    EXPECT_NEAR(zero.result_values(0).amp(), 1, 0.01);
    EXPECT_NEAR(zero.result_values(0).fwhm().x(), 12, 0.1);
    EXPECT_NEAR(zero.result_values(0).fwhm().y(), 8, 0.1);
    // the errors are proportional to the estimated noise
    EXPECT_NEAR(zero.result_errors(0).amp() / blank.result_errors(0).amp(), 1, 0.05);
}

TEST_F(ImageFittingTest, AllParametersFixed) {
    SetInitialValues({1, 64, 64, 20, 20, 10, 135});
    SetFixedParams(std::vector<bool>(7, true));
    FitImage(FitsImages() / "128_128_gaussian_model_one_component.fits", "all parameters are fixed");
}

TEST_F(ImageFittingTest, NoComponents) {
    SetInitialValues({0});
    for (auto fixed_params : std::vector<std::vector<bool>>{{}, {true}, {false}}) {
        SetFixedParams(fixed_params);
        FitImage(FitsImages() / "128_128_gaussian_model_one_component.fits", "no components to fit");
    }
}

TEST_F(ImageFittingTest, CenterFixedFitting) {
    auto file_path = FitsImages() / "128_128_gaussian_model_one_component.fits";
    std::vector<float> gaussian_model = {1, 64, 64, 20, 20, 10, 135};
    std::vector<bool> fixed_params = {true, true, false, false, false, false, true};
    SetInitialValues(gaussian_model);
    SetFixedParams(fixed_params);
    FitImage(file_path);
}

TEST_F(ImageFittingTest, BackgroundUnfixedFitting) {
    auto path = FitsImages() / "128_128_gaussian_model_one_component.fits";
    std::vector<float> gaussian_model = {1, 64, 64, 20, 20, 10, 135};
    std::vector<bool> fixed_params = {false, false, false, false, false, false, false};
    SetInitialValues(gaussian_model);
    SetFixedParams(fixed_params);
    FitImage(path);
}

TEST_F(ImageFittingTest, BackgroundUnfixedWithGeneratedInitialValues) {
    std::vector<float> image = Gaussian({Message::GaussianComponent(Message::DoublePoint(63, 61), 1, Message::DoublePoint(12, 8), 30)});
    for (size_t i = 0; i < image.size(); ++i) {
        image[i] += 0.1 + 0.01 * sin(double(i) * i);
    }
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const auto nan_point = Message::DoublePoint(nan, nan);
    std::vector<CARTA::GaussianComponent> initial_values = {Message::GaussianComponent(nan_point, nan, nan_point, nan)};

    CARTA::FittingResponse response;
    carta::ImageFitter image_fitter;
    ASSERT_TRUE(image_fitter.FitImage(128, 128, image.data(), 0.0, "Jy/pixel", initial_values, std::vector<bool>(7, false), 0.0,
        CARTA::FittingSolverType::Cholesky, false, false, response, [](float) {}));
    EXPECT_NEAR(response.offset_value(), 0.1, 0.001);
    EXPECT_NEAR(response.result_values(0).amp(), 1, 0.01);
    EXPECT_NEAR(response.integrated_flux_values(0), M_PI * 12 * 8 / 4 / log(2), 1);
}

TEST_F(ImageFittingTest, WidthsArePositiveAndOrdered) {
    std::vector<float> image = Gaussian({Message::GaussianComponent(Message::DoublePoint(63, 61), 1, Message::DoublePoint(12, 8), 30)});
    for (size_t i = 0; i < image.size(); ++i) {
        image[i] += 0.01 * sin(double(i) * i); // the solver needs some noise
    }

    auto check = [&](double fwhm_x, double fwhm_y, double pa, std::vector<bool> fixed, std::vector<double> expected) {
        SCOPED_TRACE(fmt::format("start at {} x {}, {} deg", fwhm_x, fwhm_y, pa));
        std::vector<CARTA::GaussianComponent> initial_values = {
            Message::GaussianComponent(Message::DoublePoint(63, 61), 1, Message::DoublePoint(fwhm_x, fwhm_y), pa)};
        CARTA::FittingResponse response;
        carta::ImageFitter image_fitter;
        ASSERT_TRUE(image_fitter.FitImage(128, 128, image.data(), 0.0, "Jy/pixel", initial_values, fixed, 0.0,
            CARTA::FittingSolverType::Cholesky, false, false, response, [](float) {}));
        EXPECT_NEAR(response.result_values(0).fwhm().x(), expected[0], 0.1);
        EXPECT_NEAR(response.result_values(0).fwhm().y(), expected[1], 0.1);
        EXPECT_NEAR(response.result_values(0).pa(), expected[2], 1);
        EXPECT_NEAR(response.integrated_flux_values(0), M_PI * 12 * 8 / 4 / log(2), 1);
    };

    const std::vector<bool> free = {false, false, false, false, false, false, true};
    check(-11, 9, 25, free, {12, 8, 30});
    check(9, 11, 115, free, {12, 8, 30});
    check(9, 11, -65, free, {12, 8, 30});
    // the user's own values stay where they are
    check(9, 11, 120, {false, false, false, false, false, true, true}, {8, 12, 120});
    check(8, 11, 115, {false, false, false, true, false, false, true}, {8, 12, 120});
}

TEST_F(ImageFittingTest, FluxUsesBeamOfCurrentPlane) {
    // The same source of 1 Jy/beam in every plane, in axis order x, y, Stokes, channel
    const int size(48), num_stokes(4), num_channels(3);
    const double fwhm(8), pixel_arcsec(60);
    casacore::Array<float> pixels(casacore::IPosition(4, size, size, num_stokes, num_channels));
    size_t i(0);
    for (auto& pixel : pixels) {
        const double dx(int(i % size) - 24), dy(int(i / size % size) - 24);
        pixel = exp(-4 * log(2) * (dx * dx + dy * dy) / (fwhm * fwhm));
        ++i;
    }

    // Every beam of a table has a different width, in pixels
    auto beam_width = [](int channel, int stokes) { return 3.0 + channel + 0.25 * stokes; };

    auto check_flux = [&](int beam_channels, int beam_stokes) {
        casacore::ImageBeamSet beam_set(beam_channels, beam_stokes);
        for (int channel = 0; channel < beam_channels; ++channel) {
            for (int stokes = 0; stokes < beam_stokes; ++stokes) {
                casacore::Quantity width(beam_width(channel, stokes) * pixel_arcsec, "arcsec");
                beam_set.setBeam(channel, stokes, casacore::GaussianBeam(width, width, casacore::Quantity(0, "deg")));
            }
        }
        // Stokes Q is not at its usual index
        auto coords = casacore::CoordinateUtil::defaultCoords4D();
        const casacore::Vector<int> stokes_order(
            std::vector<int>{casacore::Stokes::V, casacore::Stokes::U, casacore::Stokes::Q, casacore::Stokes::I});
        coords.replaceCoordinate(casacore::StokesCoordinate(stokes_order), coords.findCoordinate(casacore::Coordinate::STOKES));
        auto image = std::make_shared<casacore::TempImage<float>>(casacore::TiledShape(pixels.shape()), coords);
        casacore::ImageInfo info;
        info.setBeams(beam_set);
        image->setImageInfo(info);
        image->setUnits("Jy/beam");
        image->put(pixels);
        Frame frame(0, FileLoader::GetLoader(image, "beam-table-test"), "0");

        CARTA::FittingRequest request;
        *request.add_initial_values() = Message::GaussianComponent(Message::DoublePoint(23, 23), 1, Message::DoublePoint(7, 7), 0);
        for (bool fixed : {false, false, false, false, false, false, true}) {
            request.add_fixed_params(fixed);
        }

        // Plinear is sqrt(2) times brighter here, and has the beam of Stokes Q
        const std::vector<std::tuple<int, int, double>> planes{{1, 1, 1.0}, {3, 3, 1.0}, {CARTA::PolarizationType::Plinear, 2, sqrt(2)}};
        for (auto [stokes, table_stokes, amp] : planes) {
            for (int channel = 0; channel < num_channels; ++channel) {
                SCOPED_TRACE(fmt::format("{}x{} beams, channel {}, Stokes {}", beam_channels, beam_stokes, channel, stokes));
                std::string message;
                frame.SetImageChannels(channel, stokes, message);
                ASSERT_EQ(message, "");

                CARTA::FittingResponse response;
                GeneratedImage model_image, residual_image;
                ASSERT_TRUE(frame.FitImage(request, response, model_image, residual_image, [](float) {})) << response.message();
                ASSERT_EQ(response.integrated_flux_values_size(), 1);
                const double width = beam_width(beam_channels > 1 ? channel : 0, beam_stokes > 1 ? table_stokes : 0);
                EXPECT_NEAR(response.integrated_flux_values(0), amp * fwhm * fwhm / (width * width), 0.01);
            }
        }
    };

    check_flux(num_channels, num_stokes);
    check_flux(num_channels, 1);
    check_flux(1, num_stokes);
}

TEST_F(ImageFittingTest, NoFluxForPolarizationNotInJy) {
    // Constant Stokes I and Q, and a source in U and V, in Jy/beam
    const int size(48);
    casacore::Array<float> pixels(casacore::IPosition(4, size, size, 4, 1));
    size_t i(0);
    for (auto& pixel : pixels) {
        const double dx(int(i % size) - 24), dy(int(i / size % size) - 24);
        const int stokes = i / size / size;
        const double source = exp(-4 * log(2) * (dx * dx + dy * dy) / 64);
        const double values[] = {10, 5, 2 * source, source};
        pixel = values[stokes] + 1e-3 * sin(double(i) * i); // the solver needs some noise
        ++i;
    }
    auto image =
        std::make_shared<casacore::TempImage<float>>(casacore::TiledShape(pixels.shape()), casacore::CoordinateUtil::defaultCoords4D());
    casacore::ImageInfo info;
    info.setRestoringBeam(
        casacore::GaussianBeam(casacore::Quantity(240, "arcsec"), casacore::Quantity(240, "arcsec"), casacore::Quantity(0, "deg")));
    image->setImageInfo(info);
    image->setUnits("Jy/beam");
    image->put(pixels);
    Frame frame(0, FileLoader::GetLoader(image, "polarization-test"), "0");

    CARTA::FittingRequest request;
    *request.add_initial_values() = Message::GaussianComponent(Message::DoublePoint(24, 24), 1, Message::DoublePoint(8, 7), 0);
    for (int i = 0; i < 7; ++i) {
        request.add_fixed_params(false);
    }

    using Polarization = CARTA::PolarizationType;
    const std::vector<std::tuple<int, double, int>> cases{{Polarization::Ptotal, 5, 1}, {Polarization::Plinear, 5, 1},
        {Polarization::PFtotal, 50, 0}, {Polarization::PFlinear, 50, 0}, {Polarization::Pangle, 0, 0}};
    for (auto [stokes, background, num_fluxes] : cases) {
        SCOPED_TRACE(stokes);
        std::string message;
        frame.SetImageChannels(0, stokes, message);
        ASSERT_EQ(message, "");

        request.set_offset(background);
        CARTA::FittingResponse response;
        GeneratedImage model_image, residual_image;
        ASSERT_TRUE(frame.FitImage(request, response, model_image, residual_image, [](float) {})) << response.message();
        EXPECT_EQ(response.integrated_flux_values_size(), num_fluxes);
    }
}

TEST_F(ImageFittingTest, NoFluxForPvImage) {
    // The beam area can't be compared with a pixel of angle times frequency
    const int size(48);
    casacore::Array<float> pixels(casacore::IPosition(2, size, size));
    size_t i(0);
    for (auto& pixel : pixels) {
        const double dx(int(i % size) - 24), dy(int(i / size) - 24);
        pixel = exp(-4 * log(2) * (dx * dx + dy * dy) / 64);
        ++i;
    }
    casacore::Matrix<double> pc(2, 2, 0.0);
    pc.diagonal() = 1.0;

    for (bool reverse : {false, true}) {
        SCOPED_TRACE(reverse ? "frequency on x" : "frequency on y");
        casacore::Vector<casacore::String> names(2, "Offset"), units(2, "arcsec");
        casacore::Vector<double> increments(2, 1.0);
        const int spectral_axis(reverse ? 0 : 1);
        names(spectral_axis) = "Frequency";
        units(spectral_axis) = "Hz";
        increments(spectral_axis) = 5e4;
        casacore::CoordinateSystem coords;
        coords.addCoordinate(
            casacore::LinearCoordinate(names, units, casacore::Vector<double>(2, 0.0), increments, pc, casacore::Vector<double>(2, 0.0)));
        auto image = std::make_shared<casacore::TempImage<float>>(casacore::TiledShape(pixels.shape()), coords);
        casacore::ImageInfo info;
        info.setRestoringBeam(
            casacore::GaussianBeam(casacore::Quantity(5, "arcsec"), casacore::Quantity(4, "arcsec"), casacore::Quantity(0, "deg")));
        image->setImageInfo(info);
        image->setUnits("Jy/beam");
        image->put(pixels);
        Frame frame(0, FileLoader::GetLoader(image, "pv-test"), "0");

        CARTA::FittingRequest request;
        *request.add_initial_values() = Message::GaussianComponent(Message::DoublePoint(23, 23), 1, Message::DoublePoint(7, 7), 0);
        for (bool fixed : {false, false, false, false, false, false, true}) {
            request.add_fixed_params(fixed);
        }
        CARTA::FittingResponse response;
        GeneratedImage model_image, residual_image;
        ASSERT_TRUE(frame.FitImage(request, response, model_image, residual_image, [](float) {})) << response.message();
        EXPECT_NEAR(response.result_values(0).amp(), 1, 0.01);
        EXPECT_EQ(response.integrated_flux_values_size(), 0);
    }
}

TEST_F(ImageFittingTest, IntegratedFluxFollowsUnitAndBeam) {
    auto path = FitsImages() / "128_128_gaussian_model_one_component.fits";
    SetInitialValues({1, 64, 64, 20, 20, 10, 135});
    SetFixedParams({false, false, false, false, false, false, true});
    const double volume = M_PI * 20 * 20 * 10 / 4 / log(2);
    const double beam_size = 5;
    const double beam_area = M_PI * beam_size * beam_size / 4 / log(2);

    auto expect_flux = [&](double beam_size, std::string unit, double flux) {
        auto response = FitImageWithBeam(path, beam_size, unit);
        ASSERT_EQ(response.integrated_flux_values_size(), 1);
        ASSERT_EQ(response.integrated_flux_errors_size(), 1);
        EXPECT_NEAR(response.integrated_flux_values(0), flux, flux * 0.01);
        EXPECT_GT(response.integrated_flux_errors(0), 0);
    };
    expect_flux(0, "Jy/pixel", volume);
    expect_flux(beam_size, "Jy/pixel", volume);
    expect_flux(beam_size, "Jy/beam", volume / beam_area);

    // the flux is unknown without the beam area, so none is sent
    EXPECT_EQ(FitImageWithBeam(path, 0, "Jy/beam").integrated_flux_values_size(), 0);
}

TEST_F(ImageFittingTest, FittingWithFov) {
    std::vector<float> gaussian_model = {1, 64, 64, 20, 20, 10, 135};
    std::vector<bool> fixed_params(6, false);
    fixed_params.push_back(true);
    SetInitialValues(gaussian_model);
    SetFixedParams(fixed_params);
    SetFov(CARTA::RegionType::RECTANGLE, {63.5, 63.5, 96, 96}, 10);
    FitImageWithFov(FitsImages() / "128_128_gaussian_model_one_component.fits", 0);
}

TEST_F(ImageFittingTest, IncorrectRegionId) {
    FitImageWithFov(FitsImages() / "128_128_gaussian_model_one_component.fits", IMAGE_REGION_ID, "region id not found");
    FitImageWithFov(FitsImages() / "128_128_gaussian_model_one_component.fits", 1, "region id not found");
}

TEST_F(ImageFittingTest, IncorrectFov) {
    FitImageWithFov(FitsImages() / "128_128_gaussian_model_one_component.fits", 0, "failed to set up field of view region");

    SetFov(CARTA::RegionType::LINE, {0, 0, 1, 1}, 0);
    FitImageWithFov(FitsImages() / "128_128_gaussian_model_one_component.fits", 0, "region is outside image or is not closed");
}

TEST_F(ImageFittingTest, FovOutsideImage) {
    SetFov(CARTA::RegionType::RECTANGLE, {-100, -100, 10, 10}, 0);
    FitImageWithFov(FitsImages() / "128_128_gaussian_model_one_component.fits", 0, "region is outside image or is not closed");
}

TEST_F(ImageFittingTest, insufficientData) {
    std::vector<float> gaussian_model = {1, 64, 64, 20, 20, 10, 135};
    std::vector<bool> fixed_params(6, false);
    fixed_params.push_back(true);
    SetInitialValues(gaussian_model);
    SetFixedParams(fixed_params);
    SetFov(CARTA::RegionType::RECTANGLE, {63.5, 63.5, 2, 2}, 0);
    FitImageWithFov(FitsImages() / "128_128_gaussian_model_one_component.fits", 0, "insufficient data points");
}
