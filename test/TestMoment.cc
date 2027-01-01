/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include "ImageGenerators/ImageMoments.h"
#include "ImageGenerators/MomentGenerator.h"
#include "Logger/Logger.h"

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/images/Images/PagedImage.h>
#include <casacore/images/Images/TempImage.h>
#include <casacore/lattices/LRegions/LCBox.h>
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

    // Check the moments of a cube with channels of 10 km/s from 1500 km/s, and 1 Jy/beam in the channel at 1600 km/s
    static void CheckVelocityMoments(casacore::MDoppler::Types doppler, casacore::SpectralCoordinate::SpecType native_type) {
        const int size(4), depth(20), line_channel(10);
        casacore::Vector<casacore::Double> velocities(depth);
        for (int i = 0; i < depth; ++i) {
            velocities(i) = 1500.0 + 10.0 * i;
        }

        casacore::SpectralCoordinate spectral_coord(casacore::MFrequency::LSRK, doppler, velocities, "km/s", 115.2712e9);
        spectral_coord.setNativeType(native_type);
        // The velocity type of an image can be radio although its spectral axis is optical velocity
        spectral_coord.setVelocity("km/s", casacore::MDoppler::RADIO);

        auto csys = casacore::CoordinateUtil::defaultCoords2D();
        csys.addCoordinate(spectral_coord);
        casacore::IPosition shape(3, size, size, depth);
        std::shared_ptr<casacore::ImageInterface<float>> image =
            std::make_shared<casacore::TempImage<float>>(casacore::TiledShape(shape), csys);
        image->setUnits(casacore::Unit("Jy/beam"));
        image->set(0.0);
        image->putSlice(casacore::Array<float>(casacore::IPosition(3, size, size, 1), 1.0f), casacore::IPosition(3, 0, 0, line_channel));

        CARTA::MomentRequest request;
        request.set_axis(CARTA::MomentAxis::SPECTRAL);
        request.set_mask(CARTA::MomentMask::Include);
        request.mutable_pixel_range()->set_min(0.5);
        request.mutable_pixel_range()->set_max(2.0);
        request.set_rest_freq(115.2712e9);
        request.mutable_spectral_range()->set_max(depth - 1);
        std::vector<std::pair<CARTA::Moment, double>> expected_values = {{CARTA::Moment::INTEGRATED_OF_THE_SPECTRUM, 10.0},
            {CARTA::Moment::INTENSITY_WEIGHTED_COORD, 1600.0}, {CARTA::Moment::MEDIAN_COORDINATE, 1600.0},
            {CARTA::Moment::COORD_OF_THE_MAX_OF_THE_SPECTRUM, 1600.0}, {CARTA::Moment::COORD_OF_THE_MIN_OF_THE_SPECTRUM, 1600.0}};
        for (auto& [moment, value] : expected_values) {
            request.add_moments(moment);
        }

        MomentGenerator generator("cube", image);
        CARTA::MomentResponse response;
        std::vector<GeneratedImage> results;
        casacore::ImageRegion region(casacore::LCBox(casacore::IPosition(3, 0), shape - 1, shape));
        generator.CalculateMoments(0, region, 2, -1, 0, [](float progress) {}, request, response, results, RegionState(), "");
        ASSERT_TRUE(response.success()) << response.message();
        ASSERT_EQ(results.size(), expected_values.size());

        for (size_t i = 0; i < results.size(); ++i) {
            auto data = results[i].image->get();
            EXPECT_NEAR(data(casacore::IPosition(data.ndim(), 0)), expected_values[i].second, 1e-2) << results[i].name;

            // The history has the velocity range in the velocity definition of the moments
            std::string history;
            const auto& logger = results[i].image->logger();
            for (auto it = logger.begin(); it != logger.end(); ++it) {
                history += it->message();
            }
            std::string definition = doppler == casacore::MDoppler::OPTICAL ? "optical" : "radio";
            EXPECT_NE(history.find("[1500.0000, 1690.0000](km/s, " + definition + ")"), std::string::npos) << history;
        }

        // The input image is not changed
        EXPECT_EQ(image->coordinates().spectralCoordinate().velocityDoppler(), casacore::MDoppler::RADIO);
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

TEST_F(MomentTest, OpticalVelocity) {
    CheckVelocityMoments(casacore::MDoppler::OPTICAL, casacore::SpectralCoordinate::VOPT);
}

TEST_F(MomentTest, RadioVelocity) {
    CheckVelocityMoments(casacore::MDoppler::RADIO, casacore::SpectralCoordinate::VRAD);
}
