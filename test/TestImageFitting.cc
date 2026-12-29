/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#define SQ_FWHM_TO_SIGMA 1 / 8 / log(2)
#define DEG_TO_RAD M_PI / 180.0

#include <future>

#include <gtest/gtest.h>

#include "Frame/Frame.h"
#include "ImageData/FileLoader.h"
#include "ImageFitting/ImageFitter.h"
#include "Logger/Logger.h"
#include "Region/RegionHandler.h"

#include "CommonTestUtilities.h"
#include "ReadHookImage.h"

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
        std::vector<float> expect_model_data = Gaussian(result_values);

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

    static std::vector<float> Gaussian(const std::vector<CARTA::GaussianComponent>& result_values) {
        std::vector<float> result(128 * 128, 0.0);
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

// Fits of the same image that run at the same time
class ConcurrentFittingTest : public ::testing::Test {
public:
    void SetUp() override {
        auto loader = carta::FileLoader::GetLoader(FitsImages() / "128_128_gaussian_model_three_components.fits");
        _frame = std::make_shared<Frame>(0, loader, "0");
    }

    // Request to fit components at the given centers, in the whole image or in a square field of view around the first center
    static CARTA::FittingRequest Request(const std::vector<double>& centers, bool use_fov) {
        CARTA::FittingRequest request;
        request.set_file_id(0);
        request.set_region_id(use_fov ? 0 : IMAGE_REGION_ID);
        for (double center : centers) {
            *request.add_initial_values() =
                Message::GaussianComponent(Message::DoublePoint(center + 1, center - 1), 18, Message::DoublePoint(18, 12), 205);
        }
        for (size_t i = 0; i < centers.size() * 6; i++) {
            request.add_fixed_params(false);
        }
        request.add_fixed_params(true); // background offset
        if (use_fov) {
            auto* fov_info = request.mutable_fov_info();
            fov_info->set_region_type(CARTA::RegionType::RECTANGLE);
            *fov_info->add_control_points() = Message::Point(centers[0], centers[0]);
            *fov_info->add_control_points() = Message::Point(30, 30);
        }
        return request;
    }

    CARTA::FittingResponse Fit(const CARTA::FittingRequest& request, GeneratorProgressCallback progress_callback = [](float) {}) {
        CARTA::FittingResponse response;
        GeneratedImage model_image, residual_image;
        if (request.region_id() == IMAGE_REGION_ID) {
            _frame->FitImage(request, response, model_image, residual_image, progress_callback);
        } else {
            _region_handler.FitImage(request, response, _frame, model_image, residual_image, progress_callback);
        }
        return response;
    }

    // Runs the whole second fit in another thread, while the first one waits in its first iteration
    std::pair<CARTA::FittingResponse, CARTA::FittingResponse> FitDuringFit(
        const CARTA::FittingRequest& first, const CARTA::FittingRequest& second,
        GeneratorProgressCallback second_progress_callback = [](float) {}) {
        CARTA::FittingResponse second_response;
        bool started(false);
        auto first_response = Fit(first, [&](float) {
            if (!started) {
                started = true;
                second_response = std::async(std::launch::async, [&]() { return Fit(second, second_progress_callback); }).get();
            }
        });
        return {first_response, second_response};
    }

    void ExpectSameAsAlone(bool first_uses_fov, bool second_uses_fov) {
        auto first = Request({64, 32, 96}, first_uses_fov);
        auto second = Request({96}, second_uses_fov);
        if (first_uses_fov) {
            first = Request({32}, true);
        }
        auto first_alone = Fit(first);
        auto second_alone = Fit(second);
        ASSERT_TRUE(first_alone.success()) << first_alone.message();
        ASSERT_TRUE(second_alone.success()) << second_alone.message();

        auto [first_response, second_response] = FitDuringFit(first, second);
        EXPECT_EQ(first_response.DebugString(), first_alone.DebugString());
        EXPECT_EQ(second_response.DebugString(), second_alone.DebugString());
    }

protected:
    std::shared_ptr<Frame> _frame;
    carta::RegionHandler _region_handler;
};

TEST_F(ConcurrentFittingTest, ImageFitDuringImageFit) {
    ExpectSameAsAlone(false, false);
}

TEST_F(ConcurrentFittingTest, FovFitDuringImageFit) {
    ExpectSameAsAlone(false, true);
}

TEST_F(ConcurrentFittingTest, ImageFitDuringFovFit) {
    ExpectSameAsAlone(true, false);
}

TEST_F(ConcurrentFittingTest, FovFitDuringFovFit) {
    ExpectSameAsAlone(true, true);
}

TEST_F(ConcurrentFittingTest, StopFittingStopsAllFits) {
    auto [first_response, second_response] =
        FitDuringFit(Request({64, 32, 96}, false), Request({96}, true), [&](float) { _frame->StopFitting(); });
    for (const auto& response : {first_response, second_response}) {
        EXPECT_FALSE(response.success());
        EXPECT_EQ(response.message(), "task cancelled");
    }

    // The next fit is not stopped
    EXPECT_TRUE(Fit(Request({96}, true)).success());
}

TEST_F(ConcurrentFittingTest, StopFittingAfterAnotherFitEnded) {
    int num_progress(0);
    auto response = Fit(Request({64, 32, 96}, false), [&](float) {
        if (++num_progress == 1) {
            EXPECT_TRUE(std::async(std::launch::async, [this]() { return Fit(Request({96}, false)); }).get().success());
            _frame->StopFitting();
        }
    });
    EXPECT_FALSE(response.success());
    EXPECT_EQ(response.message(), "task cancelled");
}

TEST_F(ConcurrentFittingTest, FovFitsStartedTogether) {
    // Each fit needs its own field of view, whichever of them starts or ends first
    const std::vector<double> centers = {32, 64, 96};
    std::vector<std::string> alone;
    for (double center : centers) {
        auto response = Fit(Request({center}, true));
        ASSERT_TRUE(response.success()) << response.message();
        alone.push_back(response.DebugString());
    }

    for (int i = 0; i < 20; i++) {
        std::vector<std::future<CARTA::FittingResponse>> fits;
        for (double center : centers) {
            fits.push_back(std::async(std::launch::async, [this, center]() { return Fit(Request({center}, true)); }));
        }
        for (size_t j = 0; j < fits.size(); j++) {
            EXPECT_EQ(fits[j].get().DebugString(), alone[j]);
        }
    }
}

TEST_F(ConcurrentFittingTest, StopWhileReadingImage) {
    auto image = std::make_shared<ReadHookImage>(casacore::IPosition(3, 64, 64, 1));
    casacore::Array<float> pixels(image->shape());
    indgen(pixels);
    image->put(pixels);
    _frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(image, "stop-fit"), "0", 0, false);
    bool read(false);
    image->SetReadHook([&](const casacore::Slicer&) {
        read = true;
        _frame->StopFitting();
    });
    int progress(0);
    auto response = Fit(Request({32}, false), [&](float) { ++progress; });
    EXPECT_TRUE(read);
    EXPECT_FALSE(response.success());
    EXPECT_EQ(response.message(), "task cancelled");
    EXPECT_EQ(progress, 0);
}

TEST_F(ConcurrentFittingTest, CloseStopsRunningFit) {
    for (bool use_fov : {false, true}) {
        SCOPED_TRACE(use_fov ? "field of view" : "whole image");
        SetUp();
        std::future<void> close;
        auto close_status = std::future_status::deferred;
        auto response = Fit(Request({32}, use_fov), [&](float) {
            if (!close.valid()) {
                close = std::async(std::launch::async, [&]() { _frame->WaitForTaskCancellation(); });
                close_status = close.wait_for(std::chrono::milliseconds(300));
            }
        });
        ASSERT_TRUE(close.valid()) << "The fit reported no progress";
        close.get();
        EXPECT_EQ(close_status, std::future_status::timeout) << "The image closed under the running fit";
        EXPECT_FALSE(response.success());
        EXPECT_EQ(response.message(), "task cancelled");
    }
}

TEST_F(ConcurrentFittingTest, FitDoesNotStartAfterClose) {
    // The request was sent before the image closed, but starts after it
    _frame->WaitForTaskCancellation();
    for (bool use_fov : {false, true}) {
        int num_progress(0);
        auto response = Fit(Request({32}, use_fov), [&](float) { ++num_progress; });
        EXPECT_FALSE(response.success());
        EXPECT_EQ(response.message(), "task cancelled");
        EXPECT_EQ(num_progress, 0);
    }
}

TEST_F(ConcurrentFittingTest, StopBeforeFitStarts) {
    // The frame can stop a fitter as soon as it knows it, while the image data are still being read
    std::vector<float> image(64 * 64);
    for (size_t i = 0; i < image.size(); i++) {
        double x = i % 64 - 32.0, y = i / 64 - 32.0;
        image[i] = exp(-(x * x + y * y) / 50) + 0.01 * sin(double(i) * i);
    }
    auto fit = [&](carta::ImageFitter& fitter, int& num_progress) {
        CARTA::FittingResponse response;
        std::vector<CARTA::GaussianComponent> initial_values = {
            Message::GaussianComponent(Message::DoublePoint(31, 33), 0.9, Message::DoublePoint(10, 12), 0)};
        fitter.FitImage(64, 64, image.data(), 0.0, "", initial_values, {false, false, false, false, false, false, true}, 0.0,
            CARTA::FittingSolverType::Cholesky, false, false, response, [&](float) { ++num_progress; });
        return response;
    };

    int num_progress(0);
    carta::ImageFitter fitter;
    ASSERT_TRUE(fit(fitter, num_progress).success());
    ASSERT_GT(num_progress, 0);

    num_progress = 0;
    carta::ImageFitter stopped_fitter;
    stopped_fitter.StopFitting();
    auto response = fit(stopped_fitter, num_progress);
    EXPECT_FALSE(response.success());
    EXPECT_EQ(response.message(), "task cancelled");
    EXPECT_EQ(num_progress, 0);
}

TEST_F(ConcurrentFittingTest, ClosedFrameDoesNotReadPixels) {
    auto image = std::make_shared<ReadHookImage>(casacore::IPosition(3, 64, 64, 1));
    _frame = std::make_shared<Frame>(0, carta::FileLoader::GetLoader(image, "closed-fit"), "0", 0, false);
    _frame->WaitForTaskCancellation();
    image->SetReadHook([](const casacore::Slicer&) { ADD_FAILURE() << "Read pixels after close"; });
    auto response = Fit(Request({32}, false));
    EXPECT_FALSE(response.success());
    EXPECT_EQ(response.message(), "task cancelled");
}
