/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include "ImageData/FileLoader.h"
#include "ImageGenerators/ImageMoments.h"
#include "ImageGenerators/MomentGenerator.h"
#include "Logger/Logger.h"
#include "Region/RegionHandler.h"

#include <casacore/images/Images/PagedImage.h>
#include <imageanalysis/ImageAnalysis/ImageMoments.h>

#include "CommonTestUtilities.h"
#include "src/Frame/Frame.h"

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

    static std::string GetHistory(const GeneratedImage& image) {
        std::string history;
        for (const auto& entry : image.image->logger()) {
            history += entry.message();
        }
        return history;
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

TEST_F(MomentTest, RegionMomentsAsFirstRegionRequest) {
    // No requirements are set for the region before the moments are requested
    auto frame = std::make_shared<Frame>(0, FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0");
    carta::RegionHandler region_handler;
    int region_id(-1);
    RegionState region_state(0, CARTA::RegionType::RECTANGLE, {Message::Point(5.0, 5.0), Message::Point(4.0, 4.0)}, 0.0);
    ASSERT_TRUE(region_handler.SetRegion(region_id, region_state, frame->CoordinateSystem()));

    CARTA::MomentRequest request;
    request.set_region_id(region_id);
    request.add_moments(CARTA::Moment::INTEGRATED_OF_THE_SPECTRUM);
    request.mutable_spectral_range()->set_max(frame->Depth() - 1);

    CARTA::MomentResponse response;
    std::vector<GeneratedImage> images;
    EXPECT_TRUE(region_handler.CalculateMoments(0, region_id, frame, [](float) {}, request, response, images));
    EXPECT_TRUE(response.success()) << response.message();
    EXPECT_EQ(images.size(), 1);
}

TEST_F(MomentTest, OtherRestFrequencyLeavesImageUnchanged) {
    const double image_rest_freq(1.42), moment_rest_freq(1.5); // GHz

    for (const casacore::String unit : {"Hz", "GHz"}) {
        SCOPED_TRACE(unit);
        auto path = (TestRoot() / "data" / "generated" / ("moment_rest_freq_" + unit + ".image")).string();
        double scale = casacore::Quantity(1, "GHz").getValue(unit);
        {
            casacore::SpectralCoordinate spectral_coord(casacore::MFrequency::LSRK, image_rest_freq * 1e9, 1e5, 0, image_rest_freq * 1e9);
            spectral_coord.setWorldAxisUnits(casacore::Vector<casacore::String>(1, unit));
            auto csys = casacore::CoordinateUtil::defaultCoords2D();
            csys.addCoordinate(spectral_coord);
            casacore::PagedImage<float> image(casacore::IPosition(3, 8, 8, 10), csys, path);
            image.set(1.0);
        }

        auto image = std::make_shared<casacore::PagedImage<float>>(path);
        ASSERT_EQ(image->coordinates().spectralCoordinate().worldAxisUnits()(0), unit);
        ASSERT_DOUBLE_EQ(image->coordinates().spectralCoordinate().restFrequency(), image_rest_freq * scale);

        CARTA::MomentRequest request;
        request.add_moments(CARTA::Moment::INTENSITY_WEIGHTED_COORD);
        request.mutable_spectral_range()->set_max(9);
        request.set_rest_freq(moment_rest_freq * 1e9);
        CARTA::MomentResponse response;
        std::vector<GeneratedImage> images;
        casacore::ImageRegion region(casacore::LCBox(image->shape()));
        MomentGenerator(path, image).CalculateMoments(0, region, 2, -1, 0, [](float) {}, request, response, images, RegionState(), "I");
        ASSERT_TRUE(response.success()) << response.message();
        ASSERT_EQ(images.size(), 1);

        // Another program can still write to the image, and its rest frequency is the same
        EXPECT_FALSE(image->table().hasLock(casacore::FileLocker::Write));
        EXPECT_DOUBLE_EQ(image->coordinates().spectralCoordinate().restFrequency(), image_rest_freq * scale);

        // The moment image and its history have the velocities for the requested rest frequency
        auto velocity = [&](int channel) { return casacore::C::c / 1e3 * (1.0 - (image_rest_freq + channel * 1e-4) / moment_rest_freq); };
        EXPECT_NEAR(images[0].image->getAt(casacore::IPosition(3, 0)), (velocity(0) + velocity(9)) / 2.0, 0.01);
        EXPECT_NE(GetHistory(images[0]).find(fmt::format("[{:.4f}, {:.4f}](km/s)", velocity(0), velocity(9))), std::string::npos)
            << GetHistory(images[0]);
    }
}

TEST_F(MomentTest, HistoryHasBoxOfWholeImage) {
    auto frame = std::make_shared<Frame>(0, FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0");
    StokesRegion stokes_region;
    ASSERT_TRUE(frame->GetImageRegion(0, AxisRange(0, frame->Depth() - 1), 0, stokes_region));

    CARTA::MomentRequest request;
    request.add_moments(CARTA::Moment::INTEGRATED_OF_THE_SPECTRUM);
    request.mutable_spectral_range()->set_max(frame->Depth() - 1);
    CARTA::MomentResponse response;
    std::vector<GeneratedImage> images;
    ASSERT_TRUE(frame->CalculateMoments(0, [](float) {}, stokes_region, request, response, images, RegionState()));

    // Center and size of the image of 10 x 10 pixels
    EXPECT_NE(GetHistory(images.at(0)).find("rotbox[[4.5000pix, 4.5000pix], [10.0000pix, 10.0000pix], 0.0000deg]"), std::string::npos)
        << GetHistory(images[0]);
}

TEST_F(MomentTest, MedianCoordinateLeftOutWithMessage) {
    auto frame = std::make_shared<Frame>(0, FileLoader::GetLoader(FitsImages() / "noise_3d.fits"), "0");
    StokesRegion stokes_region;
    ASSERT_TRUE(frame->GetImageRegion(0, AxisRange(0, frame->Depth() - 1), 0, stokes_region));

    // Returns the names of the images, without the name of the source image
    const auto max(CARTA::Moment::MAX_OF_THE_SPECTRUM), median_coord(CARTA::Moment::MEDIAN_COORDINATE);
    auto get_moments = [&](CARTA::MomentMask mask, float pixel_min, float pixel_max, const std::vector<CARTA::Moment>& moments,
                           CARTA::MomentResponse& response) {
        CARTA::MomentRequest request;
        for (auto moment : moments) {
            request.add_moments(moment);
        }
        request.set_mask(mask);
        request.mutable_pixel_range()->set_min(pixel_min);
        request.mutable_pixel_range()->set_max(pixel_max);
        request.mutable_spectral_range()->set_max(frame->Depth() - 1);
        std::vector<GeneratedImage> images;
        frame->CalculateMoments(0, [](float) {}, stokes_region, request, response, images, RegionState());
        std::vector<std::string> names;
        for (auto& image : images) {
            names.push_back(image.name.substr(image.name.rfind('.') + 1));
        }
        return names;
    };
    using Names = std::vector<std::string>;

    // casacore refuses the median coordinate if the range crosses zero, or without a range
    for (auto mask : {CARTA::MomentMask::Include, CARTA::MomentMask::Exclude, CARTA::MomentMask::None}) {
        SCOPED_TRACE(mask);
        CARTA::MomentResponse response;
        EXPECT_EQ(get_moments(mask, -0.5, 0.5, {median_coord, max, median_coord}, response), Names({"maximum"}));
        EXPECT_TRUE(response.success());
        EXPECT_NE(response.message().find("median coordinate"), std::string::npos) << response.message();

        CARTA::MomentResponse failed_response;
        EXPECT_TRUE(get_moments(mask, -0.5, 0.5, {median_coord}, failed_response).empty());
        EXPECT_FALSE(failed_response.success());
        EXPECT_EQ(failed_response.message(), response.message());
    }

    for (auto mask : {CARTA::MomentMask::Include, CARTA::MomentMask::Exclude}) {
        SCOPED_TRACE(mask);
        CARTA::MomentResponse response;
        EXPECT_EQ(get_moments(mask, 0.5, 1, {max, median_coord}, response), Names({"maximum", "median_coord"}));
        EXPECT_TRUE(response.success());
        EXPECT_TRUE(response.message().empty()) << response.message();
    }
}
