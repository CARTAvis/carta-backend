/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <chrono>
#include <future>
#include <thread>

#include <gtest/gtest.h>

#include "Frame/Frame.h"
#include "ImageData/FileLoader.h"
#include "ImageGenerators/ImageMoments.h"
#include "Logger/Logger.h"

#include <casacore/images/Images/PagedImage.h>
#include <imageanalysis/ImageAnalysis/ImageMoments.h>

#include "CommonTestUtilities.h"

using namespace carta;

class MomentTest : public ::testing::Test {
public:
    static void GetImageData(std::shared_ptr<const casacore::ImageInterface<casacore::Float>> image, std::vector<float>& data) {
        // Get spectral and stokes indices
        casacore::CoordinateSystem coord_sys = image->coordinates();
        casacore::Vector<casacore::Int> linear_axes = coord_sys.linearAxesNumbers();
        int spectral_axis = coord_sys.spectralAxisNumber();
        int stokes_axis = coord_sys.polarizationAxisNumber();

        // Get a slicer
        casacore::IPosition start(image->shape().size());
        start = 0;
        casacore::IPosition end(image->shape());
        end -= 1;

        if (spectral_axis >= 0) {
            start(spectral_axis) = 0;
            end(spectral_axis) = image->shape()[spectral_axis] - 1;
        }
        if (stokes_axis >= 0) {
            start(stokes_axis) = 0;
            end(stokes_axis) = 0;
        }

        // Get image data
        casacore::Slicer section(start, end, casacore::Slicer::endIsLast);
        data.resize(section.length().product());
        casacore::Array<float> tmp(section.length(), data.data(), casacore::StorageInitPolicy::SHARE);
        casacore::SubImage<float> subimage(*image, section);
        casacore::RO_MaskedLatticeIterator<float> lattice_iter(subimage);

        for (lattice_iter.reset(); !lattice_iter.atEnd(); ++lattice_iter) {
            casacore::Array<float> cursor_data = lattice_iter.cursor();
            casacore::IPosition cursor_shape(lattice_iter.cursorShape());
            casacore::IPosition cursor_position(lattice_iter.position());
            casacore::Slicer cursor_slicer(cursor_position, cursor_shape); // where to put the data
            tmp(cursor_slicer) = cursor_data;
        }
    }

    static void CompareImageData(std::shared_ptr<const casacore::ImageInterface<casacore::Float>> image1,
        std::shared_ptr<const casacore::ImageInterface<casacore::Float>> image2) {
        std::vector<float> data1;
        std::vector<float> data2;
        GetImageData(image1, data1);
        GetImageData(image2, data2);
        EXPECT_EQ(data1.size(), data2.size());

        if (data1.size() == data2.size()) {
            for (int i = 0; i < data1.size(); ++i) {
                EXPECT_FLOAT_EQ(data1[i], data2[i]);
            }
        }
    }

    static void GenerateMoments(const std::shared_ptr<casacore::ImageInterface<float>>& image, int moments_axis) {
        ASSERT_TRUE(image) << "Image must not be null";
        // create casa/carta moments generators
        casacore::LogOrigin casa_log("casa::ImageMoment", "createMoments", WHERE);
        casacore::LogIO casa_os(casa_log);
        casacore::LogOrigin carta_log("carta::ImageMoment", "createMoments", WHERE);
        casacore::LogIO carta_os(carta_log);
        casa::ImageMoments<float> casa_image_moments(*image, casa_os, true);
        carta::ImageMoments<float> carta_image_moments(*image, carta_os, nullptr, true);

        // set moment types
        casacore::Vector<casacore::Int> moments(12);
        moments[0] = 0;   // AVERAGE
        moments[1] = 1;   // INTEGRATED
        moments[2] = 2;   // WEIGHTED_MEAN_COORDINATE
        moments[3] = 3;   // WEIGHTED_DISPERSION_COORDINATE
        moments[4] = 4;   // MEDIAN
        moments[5] = 6;   // STANDARD_DEVIATION
        moments[6] = 7;   // RMS
        moments[7] = 8;   // ABS_MEAN_DEVIATION
        moments[8] = 9;   // MAXIMUM
        moments[9] = 10;  // MAXIMUM_COORDINATE
        moments[10] = 11; // MINIMUM
        moments[11] = 12; // MINIMUM_COORDINATE

        // the other settings
        casacore::Vector<float> include_pix;
        casacore::Vector<float> exclude_pix;
        casacore::Bool do_temp(true);
        casacore::Bool remove_axis(false);

        ASSERT_LT(moments_axis, image->shape().size()) << "Moment axis out of range for image shape";

        // calculate moments with casa moment generator
        casa_image_moments.setMoments(moments);
        casa_image_moments.setMomentAxis(moments_axis);
        casa_image_moments.setInExCludeRange(include_pix, exclude_pix);
        auto casa_results = casa_image_moments.createMoments(do_temp, "casa_image_moments", remove_axis);

        // calculate moments with carta moment generator
        carta_image_moments.setMoments(moments);
        carta_image_moments.setMomentAxis(moments_axis);
        carta_image_moments.setInExCludeRange(include_pix, exclude_pix);
        auto carta_results = carta_image_moments.createMoments(do_temp, "carta_image_moments", remove_axis);

        // check the consistency of casa/carta results
        EXPECT_EQ(casa_results.size(), carta_results.size());
        EXPECT_EQ(carta_results.size(), moments.size());

        for (int i = 0; i < casa_results.size(); ++i) {
            auto casa_moment_image = dynamic_pointer_cast<casacore::ImageInterface<casacore::Float>>(casa_results[i]);
            auto carta_moment_image = dynamic_pointer_cast<casacore::ImageInterface<casacore::Float>>(carta_results[i]);

            ASSERT_TRUE(casa_moment_image) << "CASA moment image is null at index " << i;
            ASSERT_TRUE(carta_moment_image) << "CARTA moment image is null at index " << i;

            EXPECT_EQ(casa_moment_image->shape().size(), carta_moment_image->shape().size());
            CompareImageData(casa_moment_image, carta_moment_image);
        }
    }
};

TEST_F(MomentTest, CheckConsistency) {
    auto file_path = FitsImages() / "M17_SWex_unittest.fits";
    std::shared_ptr<casacore::ImageInterface<float>> image = std::make_shared<casacore::FITSImage>(file_path.string());
    int moment_axis(2);

    GenerateMoments(image, moment_axis);
}

TEST_F(MomentTest, CheckConsistencyForBeamConvolutions) {
    auto file_path = FitsImages() / "small_perplanebeam.fits";
    std::shared_ptr<casacore::ImageInterface<float>> image = std::make_shared<casacore::FITSImage>(file_path.string());
    int moment_axis(2);

    GenerateMoments(image, moment_axis);
}

// Moment requests for the same image that overlap
class MomentFrame : public Frame {
public:
    using Frame::_image_mutex;
    using Frame::Frame;

    bool WaitForGenerators(size_t count) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            {
                std::lock_guard<std::mutex> guard(_moment_generators_mutex);
                if (_moment_generators.size() == count) {
                    return true;
                }
            }
            std::this_thread::yield();
        }
        return false;
    }
};

class ConcurrentMomentTest : public ::testing::Test {
public:
    struct Result {
        CARTA::MomentResponse response;
        std::vector<GeneratedImage> images;
    };

    void SetUp() override {
        auto loader = carta::FileLoader::GetLoader(FitsImages() / "M17_SWex_unittest.fits");
        _frame = std::make_shared<MomentFrame>(0, loader, "0");
    }

    static CARTA::MomentRequest Request(CARTA::Moment moment) {
        CARTA::MomentRequest request;
        request.set_file_id(0);
        request.set_region_id(IMAGE_REGION_ID);
        request.set_axis(CARTA::MomentAxis::SPECTRAL);
        request.add_moments(moment);
        request.set_mask(CARTA::MomentMask::None);
        return request;
    }

    Result Calculate(CARTA::Moment moment, GeneratorProgressCallback progress_callback = [](float) {}) {
        Result result;
        auto request = Request(moment);
        request.set_rest_freq(_frame->CoordinateSystem()->spectralCoordinate().restFrequency());
        StokesRegion stokes_region;
        EXPECT_TRUE(_frame->GetImageRegion(0, AxisRange(0, _frame->Depth() - 1), 0, stokes_region));
        _frame->CalculateMoments(0, progress_callback, stokes_region, request, result.response, result.images);
        return result;
    }

    // Starts the second request during the first one, and runs the action when the second one waits for the image
    std::pair<Result, Result> CalculateDuringCalculation(
        CARTA::Moment first, CARTA::Moment second, std::function<void()> action = []() {}) {
        std::future<Result> second_result;
        auto first_result = Calculate(first, [&](float) {
            if (!second_result.valid()) {
                second_result = std::async(std::launch::async, [&]() { return Calculate(second); });
                EXPECT_TRUE(_frame->WaitForGenerators(2));
                action();
            }
        });
        EXPECT_TRUE(second_result.valid()) << "The first request reported no progress";
        return {std::move(first_result), second_result.valid() ? second_result.get() : Result()};
    }

    static void ExpectCancelled(const Result& result) {
        EXPECT_TRUE(result.response.cancel());
        EXPECT_TRUE(result.images.empty());
    }

    static void ExpectSame(const Result& result, const Result& expected) {
        EXPECT_EQ(result.response.DebugString(), expected.response.DebugString());
        ASSERT_EQ(result.images.size(), 1);
        ASSERT_EQ(expected.images.size(), 1);
        EXPECT_EQ(result.images[0].name, expected.images[0].name);
        MomentTest::CompareImageData(result.images[0].image, expected.images[0].image);
    }

protected:
    std::shared_ptr<MomentFrame> _frame;
};

TEST_F(ConcurrentMomentTest, BothRequestsGetTheirMoments) {
    auto first_alone = Calculate(CARTA::Moment::INTEGRATED_OF_THE_SPECTRUM);
    auto second_alone = Calculate(CARTA::Moment::MAX_OF_THE_SPECTRUM);
    ASSERT_TRUE(first_alone.response.success()) << first_alone.response.message();
    ASSERT_TRUE(second_alone.response.success()) << second_alone.response.message();

    auto [first, second] = CalculateDuringCalculation(CARTA::Moment::INTEGRATED_OF_THE_SPECTRUM, CARTA::Moment::MAX_OF_THE_SPECTRUM);
    ExpectSame(first, first_alone);
    ExpectSame(second, second_alone);
}

TEST_F(ConcurrentMomentTest, StopStopsRunningAndWaitingRequests) {
    auto [first, second] = CalculateDuringCalculation(
        CARTA::Moment::INTEGRATED_OF_THE_SPECTRUM, CARTA::Moment::MAX_OF_THE_SPECTRUM, [&]() { _frame->StopMomentCalc(); });
    ExpectCancelled(first);
    ExpectCancelled(second);

    // The next request is not stopped
    auto next = Calculate(CARTA::Moment::MAX_OF_THE_SPECTRUM);
    EXPECT_FALSE(next.response.cancel());
    EXPECT_EQ(next.images.size(), 1);
}

TEST_F(ConcurrentMomentTest, CloseStopsRunningAndWaitingRequests) {
    std::future<void> close;
    auto [first, second] = CalculateDuringCalculation(CARTA::Moment::INTEGRATED_OF_THE_SPECTRUM, CARTA::Moment::MAX_OF_THE_SPECTRUM, [&]() {
        close = std::async(std::launch::async, [&]() { _frame->WaitForTaskCancellation(); });
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (_frame->IsConnected() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::yield();
        }
        EXPECT_FALSE(_frame->IsConnected());
    });
    close.get();
    ExpectCancelled(first);
    ExpectCancelled(second);

    // A request that was sent before the image closed, but starts after it
    ExpectCancelled(Calculate(CARTA::Moment::MAX_OF_THE_SPECTRUM));
}

TEST_F(ConcurrentMomentTest, WaitingRequestLeavesImageAlone) {
    auto image = _frame->GetImage();
    auto request = Request(CARTA::Moment::MAX_OF_THE_SPECTRUM);
    StokesRegion region;
    ASSERT_TRUE(_frame->GetImageRegion(0, AxisRange(0, _frame->Depth() - 1), 0, region));
    std::unique_lock<std::mutex> lock(_frame->_image_mutex);
    auto owners = image.use_count();
    Result result;
    auto pending = std::async(
        std::launch::async, [&]() { _frame->CalculateMoments(0, [](float) {}, region, request, result.response, result.images); });
    EXPECT_TRUE(_frame->WaitForGenerators(1));
    EXPECT_EQ(image.use_count(), owners) << "The waiting generator acquired the image before the lock";
    _frame->StopMomentCalc();
    lock.unlock();
    pending.get();
    ExpectCancelled(result);
}
