/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include "ImageGenerators/ImageMoments.h"
#include "Logger/Logger.h"

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/coordinates/Coordinates/TabularCoordinate.h>
#include <casacore/images/Images/PagedImage.h>
#include <casacore/images/Images/TempImage.h>
#include <casacore/lattices/Lattices/ArrayLattice.h>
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
        EXPECT_TRUE(casacore::allEQ(image1->getMask(), image2->getMask()));
    }

    // Dispersion of each profile along the spectral axis 2 of Stokes 0, computed in double precision about the mean coordinate: in
    // radio velocity if the image has a rest frequency, otherwise in frequency. It is masked for a zero sum or variance, or for
    // fewer than two nonzero values.
    static void ReferenceDispersion(
        const casacore::ImageInterface<float>& image, std::vector<float>& dispersion, std::vector<bool>& valid) {
        casacore::SpectralCoordinate spectral = image.coordinates().spectralCoordinate();
        spectral.setVelocity("km/s", casacore::MDoppler::RADIO);
        bool to_velocity = spectral.restFrequency() > 0;
        const auto& shape = image.shape();
        std::vector<double> coordinates(shape[2]);
        for (int z = 0; z < shape[2]; ++z) {
            double frequency;
            spectral.toWorld(frequency, z);
            if (to_velocity) {
                spectral.frequencyToVelocity(coordinates[z], frequency);
            } else {
                coordinates[z] = frequency;
            }
        }

        for (int y = 0; y < shape[1]; ++y) {
            for (int x = 0; x < shape[0]; ++x) {
                casacore::IPosition start(shape.size(), 0), length(shape.size(), 1);
                start[0] = x;
                start[1] = y;
                length[2] = shape[2];
                casacore::Array<float> values = image.getSlice(start, length, true);
                casacore::Array<bool> mask = image.getMaskSlice(start, length, true);
                double sum(0), sum_v(0);
                int n(0);
                for (int z = 0; z < shape[2]; ++z) {
                    if (mask(casacore::IPosition(1, z))) {
                        double value = values(casacore::IPosition(1, z));
                        sum += value;
                        sum_v += value * coordinates[z];
                        n += (value != 0);
                    }
                }
                double variance(0);
                if (sum != 0) {
                    double mean = sum_v / sum;
                    for (int z = 0; z < shape[2]; ++z) {
                        if (mask(casacore::IPosition(1, z))) {
                            variance += values(casacore::IPosition(1, z)) * (coordinates[z] - mean) * (coordinates[z] - mean);
                        }
                    }
                    variance = std::abs(variance / sum);
                }
                valid.push_back(n > 1 && variance > 0);
                dispersion.push_back(valid.back() ? std::sqrt(variance) : 0);
            }
        }
    }

    // The image whose moments carta computes: an image with a beam for each plane is first convolved to their common beam
    static std::shared_ptr<const casacore::ImageInterface<float>> MomentInput(
        const std::shared_ptr<casacore::ImageInterface<float>>& image) {
        if (!image->imageInfo().hasMultipleBeams()) {
            return image;
        }
        casacore::GaussianBeam beam = casa::CasaImageBeamSet(image->imageInfo().getBeamSet()).getCommonBeam();
        carta::Image2DConvolver<float> convolver(image, nullptr, "", "", false, nullptr);
        auto dir_axes = image->coordinates().directionAxesNumbers();
        convolver.setAxes(std::make_pair(dir_axes[0], dir_axes[1]));
        convolver.setKernel("gaussian", beam.getMajor(), beam.getMinor(), beam.getPA(true));
        convolver.setScale(-1);
        convolver.setTargetRes(true);
        return convolver.convolve();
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
            SCOPED_TRACE("moment " + std::to_string(moments[i]));
            if (moments[i] != casa::MomentsBase<float>::WEIGHTED_DISPERSION_COORDINATE) {
                CompareImageData(casa_moment_image, carta_moment_image);
            } else {
                // casa squares the mean coordinate in single precision, so the dispersion is compared with a reference instead
                std::vector<float> data, reference;
                std::vector<bool> valid;
                GetImageData(carta_moment_image, data);
                ReferenceDispersion(*MomentInput(image), reference, valid);
                ASSERT_EQ(data.size(), reference.size());
                casacore::Array<bool> mask = carta_moment_image->getMask();
                ASSERT_EQ(mask.nelements(), valid.size());
                auto mask_iter = mask.begin();
                for (int j = 0; j < data.size(); ++j, ++mask_iter) {
                    EXPECT_EQ(*mask_iter, valid[j]) << "pixel " << j;
                    if (valid[j]) {
                        EXPECT_NEAR(data[j], reference[j], 1e-6 * std::max(1.0f, reference[j])) << "pixel " << j;
                    }
                }
            }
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
    ASSERT_TRUE(image->imageInfo().hasMultipleBeams()); // so that the moments are computed from the convolved image
    int moment_axis(2);

    GenerateMoments(image, moment_axis);
}

class MomentValueTest : public ::testing::Test {
public:
    // A cube of one pixel with a frequency axis: n channels of width cdelt Hz from crval Hz
    static std::shared_ptr<casacore::TempImage<float>> MakeCube(const std::vector<float>& spectrum, double crval, double cdelt,
        double rest_frequency = 0, casacore::MDoppler::Types doppler = casacore::MDoppler::RADIO,
        const std::string& velocity_unit = "km/s") {
        casacore::CoordinateSystem csys;
        casacore::CoordinateUtil::addDirAxes(csys);
        casacore::SpectralCoordinate spectral(casacore::MFrequency::LSRK, crval, cdelt, 0.0, rest_frequency);
        spectral.setVelocity(velocity_unit, doppler);
        csys.addCoordinate(spectral);
        casacore::IPosition shape(3, 1, 1, spectrum.size());
        auto image = std::make_shared<casacore::TempImage<float>>(casacore::TiledShape(shape), csys);
        casacore::Array<float> values(shape);
        for (size_t i = 0; i < spectrum.size(); ++i) {
            values(casacore::IPosition(3, 0, 0, i)) = spectrum[i];
        }
        image->put(values);
        image->setUnits("K");
        return image;
    }

    struct MomentValue {
        float value;
        bool mask;
        casacore::Unit unit;
    };

    static MomentValue GetMoment(const std::shared_ptr<casacore::TempImage<float>>& image, int moment,
        const std::vector<float>& include = {}, const std::vector<float>& exclude = {}) {
        casacore::LogOrigin log("carta::ImageMoment", "createMoments", WHERE);
        casacore::LogIO os(log);
        carta::ImageMoments<float> image_moments(*image, os, nullptr, true);
        EXPECT_TRUE(image_moments.setMoments(casacore::Vector<casacore::Int>(1, moment)));
        EXPECT_TRUE(image_moments.setMomentAxis(2));
        image_moments.setInExCludeRange(casacore::Vector<float>(include), casacore::Vector<float>(exclude));
        auto results = image_moments.createMoments(true, "moment", false);
        EXPECT_EQ(results.size(), 1);
        if (results.size() != 1) {
            return {0, false, casacore::Unit()};
        }
        auto result = dynamic_pointer_cast<casacore::ImageInterface<float>>(results[0]);
        casacore::IPosition origin(3, 0);
        return {result->getAt(origin), result->getMask()(origin), result->units()};
    }

    // Dispersion in channels of a spectrum, about its weighted mean channel
    static double DispersionInChannels(const std::vector<float>& spectrum) {
        double sum(0), sum_c(0), sum_cc(0);
        for (size_t i = 0; i < spectrum.size(); ++i) {
            sum += spectrum[i];
            sum_c += double(spectrum[i]) * i;
        }
        double mean = sum_c / sum;
        for (size_t i = 0; i < spectrum.size(); ++i) {
            sum_cc += double(spectrum[i]) * (i - mean) * (i - mean);
        }
        return std::sqrt(sum_cc / sum);
    }
};

using IM = casa::MomentsBase<float>;

TEST_F(MomentValueTest, IntegratedFrequencyUsesTheChannelWidthOnce) {
    for (double cdelt : {1e6, -1e6}) {
        auto image = MakeCube({1, 2, 3, 4, 5}, 1.42e9, cdelt); // no rest frequency, so the axis stays in Hz
        auto moment = GetMoment(image, IM::INTEGRATED);
        EXPECT_TRUE(moment.mask);
        EXPECT_FLOAT_EQ(moment.value, 15 * 1e6) << "cdelt " << cdelt;
        EXPECT_EQ(moment.unit.getName(), "K.Hz");
    }
}

TEST_F(MomentValueTest, IntegratedVelocityUsesTheVelocityWidth) {
    double rest_frequency(1.42e9), cdelt(1e6);
    auto image = MakeCube({1, 2, 3, 4, 5}, rest_frequency, cdelt, rest_frequency);
    auto moment = GetMoment(image, IM::INTEGRATED);
    EXPECT_TRUE(moment.mask);
    EXPECT_NEAR(moment.value, 15 * casacore::C::c / 1000 * cdelt / rest_frequency, 1e-3); // radio velocity is linear in frequency
    EXPECT_EQ(moment.unit.getName(), "K.km/s");
}

TEST_F(MomentValueTest, DispersionInHzIsPrecise) {
    std::vector<float> spectrum = {1, 2, 3, 4, 5};
    auto image = MakeCube(spectrum, 1.42e9, 1e6);
    auto moment = GetMoment(image, IM::WEIGHTED_DISPERSION_COORDINATE);
    EXPECT_TRUE(moment.mask);
    EXPECT_NEAR(moment.value, DispersionInChannels(spectrum) * 1e6, 1.0);
    EXPECT_EQ(moment.unit.getName(), "Hz");
    EXPECT_TRUE(moment.unit == casacore::Unit("Hz")); // a frequency, not its square
}

TEST_F(MomentValueTest, DispersionAlongAnAxisWithAnUnknownUnitKeepsItsName) {
    casacore::CoordinateSystem csys;
    casacore::CoordinateUtil::addDirAxes(csys);
    csys.addCoordinate(casacore::TabularCoordinate(0, 1, 0, "customunit", "Depth"));
    casacore::IPosition shape(3, 1, 1, 3);
    auto image = std::make_shared<casacore::TempImage<float>>(casacore::TiledShape(shape), csys);
    casacore::Array<float> values(shape);
    for (int i = 0; i < 3; ++i) {
        values(casacore::IPosition(3, 0, 0, i)) = i + 1;
    }
    image->put(values);
    image->setUnits("K");
    MomentValue moment;
    ASSERT_NO_THROW(moment = GetMoment(image, IM::WEIGHTED_DISPERSION_COORDINATE));
    EXPECT_TRUE(moment.mask);
    EXPECT_NEAR(moment.value, std::sqrt(5.0 / 9), 1e-6); // weights 1, 2, 3 at 0, 1, 2: mean 4 / 3
    EXPECT_EQ(moment.unit.getName(), "customunit");
}

TEST_F(MomentValueTest, DispersionOfANarrowLineIsPrecise) {
    // A Gaussian line of 10 channels sigma, in channels of 3908 Hz near 1.42 GHz
    std::vector<float> spectrum(64);
    for (int i = 0; i < spectrum.size(); ++i) {
        spectrum[i] = std::exp(-0.5 * std::pow((i - 31.5) / 10, 2));
    }
    double rest_frequency(1.420405752e9), cdelt(3908);
    auto in_hz = GetMoment(MakeCube(spectrum, 1.4204e9, cdelt), IM::WEIGHTED_DISPERSION_COORDINATE);
    EXPECT_TRUE(in_hz.mask);
    EXPECT_NEAR(in_hz.value, DispersionInChannels(spectrum) * cdelt, 1e-2);

    auto in_velocity = GetMoment(MakeCube(spectrum, 1.4204e9, cdelt, rest_frequency), IM::WEIGHTED_DISPERSION_COORDINATE);
    EXPECT_TRUE(in_velocity.mask);
    EXPECT_NEAR(in_velocity.value, DispersionInChannels(spectrum) * casacore::C::c / 1000 * cdelt / rest_frequency, 1e-5);
    EXPECT_EQ(in_velocity.unit.getName(), "km/s");
}

TEST_F(MomentValueTest, DispersionOfOneChannelIsMasked) {
    double rest_frequency(86.75429e9);
    auto image = MakeCube({0, 0, 0.5, 0, 0}, 86.7514e9, -244237.7, rest_frequency);
    auto dispersion = GetMoment(image, IM::WEIGHTED_DISPERSION_COORDINATE, {0.1, 1.0});
    EXPECT_FALSE(dispersion.mask);
    EXPECT_EQ(dispersion.value, 0);
    auto mean = GetMoment(image, IM::WEIGHTED_MEAN_COORDINATE, {0.1, 1.0});
    EXPECT_TRUE(mean.mask);
}

TEST_F(MomentValueTest, MedianCoordinateInterpolatesTheRunningSumOfAbsoluteValuesBetweenChannelEdges) {
    // Each channel adds its |value| from its lower edge (pixel - 0.5) to its upper edge (pixel + 0.5). |values| 1, 1, 3 add up to
    // 1, 2, 5: half of 5 is reached a sixth of the way into channel 2, at pixel 1.5 + 0.5 / 3.
    auto image = MakeCube({1, -1, 3}, 1e9, 1e6);
    auto moment = GetMoment(image, IM::MEDIAN_COORDINATE, {}, {0.5, 0.9}); // casa needs a range on one side of 0
    EXPECT_TRUE(moment.mask);
    EXPECT_NEAR(moment.value, 1e9 + (1.5 + 0.5 / 3) * 1e6, 128); // a float near 1 GHz has a step of 64 Hz
    EXPECT_EQ(moment.unit.getName(), "Hz");

    // The example of #1740: 1, 4, 5, 6 reach half of 6 two thirds of the way into channel 1
    moment = GetMoment(MakeCube({1, 3, 1, 1}, 1e9, 1e6), IM::MEDIAN_COORDINATE, {0.5, 10});
    EXPECT_NEAR(moment.value, 1e9 + (0.5 + 2.0 / 3) * 1e6, 128);

    // A symmetric spectrum has its median at its center
    moment = GetMoment(MakeCube({1, 1, 1}, 1e9, 1e6), IM::MEDIAN_COORDINATE, {0.5, 10});
    EXPECT_NEAR(moment.value, 1e9 + 1e6, 128);
    moment = GetMoment(MakeCube({2, 2}, 1e9, 1e6), IM::MEDIAN_COORDINATE, {0.5, 10});
    EXPECT_NEAR(moment.value, 1e9 + 0.5e6, 128);

    // Channel 1 is left out and adds nothing: 1, 4 at channels 0 and 2, so half of 4 is a third of the way into channel 2
    moment = GetMoment(MakeCube({1, 0, 3}, 1e9, 1e6), IM::MEDIAN_COORDINATE, {0.5, 10});
    EXPECT_NEAR(moment.value, 1e9 + (1.5 + 1.0 / 3) * 1e6, 128);
}

TEST_F(MomentValueTest, DispersionOfOneNonzeroChannelAmongZerosIsMasked) {
    // Without a range the zeros are selected too, and the rounding of the mean coordinate used to leave a tiny dispersion
    EXPECT_FALSE(GetMoment(MakeCube({0, 0.9f, 0}, 1420000000, 1), IM::WEIGHTED_DISPERSION_COORDINATE).mask);
    for (int i = 0; i < 50; ++i) {
        auto moment = GetMoment(MakeCube({0, 0.3f + i * 0.01f, 0}, 1.42e9 + i * 7, 3908), IM::WEIGHTED_DISPERSION_COORDINATE);
        EXPECT_FALSE(moment.mask) << "case " << i << ": " << moment.value;
    }
    auto moment = GetMoment(MakeCube({0, 0.7f, 0}, 1420000000, 131071), IM::WEIGHTED_DISPERSION_COORDINATE);
    EXPECT_FALSE(moment.mask) << moment.value;
    EXPECT_EQ(moment.value, 0);
}

TEST_F(MomentValueTest, DispersionOfALineFarFromTheFirstChannelIsPrecise) {
    // Without a range the zeros before the line are selected, so the coordinate offsets must not start at the first channel
    std::vector<float> spectrum(32769, 0);
    spectrum[32767] = 1e-7f;
    spectrum[32768] = 1;
    auto moment = GetMoment(MakeCube(spectrum, 1e9, 1024), IM::WEIGHTED_DISPERSION_COORDINATE);
    EXPECT_TRUE(moment.mask);
    EXPECT_NEAR(moment.value, 1024 * std::sqrt(double(1e-7f)) / (1 + double(1e-7f)), 1e-4);
}

TEST_F(MomentValueTest, NothingSelectedOrZeroSumIsMasked) {
    auto image = MakeCube({1, 2, 3}, 1e9, 1e6);
    for (int moment : {IM::AVERAGE, IM::INTEGRATED, IM::WEIGHTED_MEAN_COORDINATE, IM::MAXIMUM, IM::MEDIAN_COORDINATE}) {
        EXPECT_FALSE(GetMoment(image, moment, {5, 10}).mask) << "moment " << moment;
    }
    image = MakeCube({1, -1}, 1e9, 1e6);
    EXPECT_FALSE(GetMoment(image, IM::WEIGHTED_MEAN_COORDINATE).mask);
    EXPECT_FALSE(GetMoment(image, IM::WEIGHTED_DISPERSION_COORDINATE).mask);
    EXPECT_TRUE(GetMoment(image, IM::INTEGRATED).mask);
}

TEST_F(MomentValueTest, CoordinatesOfMaximumAndMinimumKeepTheImageVelocityType) {
    // casa converts them with the image's own velocity type, here optical, while the weighted coordinates use radio velocity
    double rest_frequency(1e9);
    auto image = MakeCube({1, 5, 2, 0.5, 3}, 0.9e9, 1e6, rest_frequency, casacore::MDoppler::OPTICAL);
    casacore::LogOrigin log("casa::ImageMoment", "createMoments", WHERE);
    casacore::LogIO os(log);
    casa::ImageMoments<float> casa_moments(*image, os, true);
    for (int moment : {IM::MAXIMUM_COORDINATE, IM::MINIMUM_COORDINATE}) {
        casa_moments.setMoments(casacore::Vector<casacore::Int>(1, moment));
        casa_moments.setMomentAxis(2);
        auto casa_result = dynamic_pointer_cast<casacore::ImageInterface<float>>(casa_moments.createMoments(true, "casa", false)[0]);
        auto carta = GetMoment(image, moment);
        EXPECT_FLOAT_EQ(carta.value, casa_result->getAt(casacore::IPosition(3, 0))) << "moment " << moment;
    }
}

TEST_F(MomentValueTest, CoordinatesOfAnImageInMetersPerSecondAreInKilometersPerSecond) {
    // The image's velocity unit sets only how its own velocities are shown, not the unit of the moments
    double rest_frequency(1e9);
    std::vector<float> spectrum = {1, 5, 2, 0.5, 3};
    auto in_km = MakeCube(spectrum, 0.99e9, 1e6, rest_frequency, casacore::MDoppler::RADIO, "km/s");
    auto in_m = MakeCube(spectrum, 0.99e9, 1e6, rest_frequency, casacore::MDoppler::RADIO, "m/s");
    for (int moment : {IM::MAXIMUM_COORDINATE, IM::MINIMUM_COORDINATE, IM::MEDIAN_COORDINATE, IM::WEIGHTED_MEAN_COORDINATE}) {
        auto expected = GetMoment(in_km, moment, {0.1, 10});
        auto actual = GetMoment(in_m, moment, {0.1, 10});
        EXPECT_FLOAT_EQ(actual.value, expected.value) << "moment " << moment;
        EXPECT_EQ(actual.unit.getName(), "km/s") << "moment " << moment;
    }
}

TEST_F(MomentValueTest, MaximumAndMinimumOfValuesBeyond1e30) {
    // casa starts the minimum at 1e30 and the maximum at -1e30, and kept them for values beyond
    auto image = MakeCube({2e30f, 3e30f, 4e30f}, 1e9, 1e6);
    EXPECT_FLOAT_EQ(GetMoment(image, IM::MINIMUM).value, 2e30f);
    EXPECT_NEAR(GetMoment(image, IM::MINIMUM_COORDINATE).value, 1e9, 128);
    image = MakeCube({-4e30f, -3e30f, -2e30f}, 1e9, 1e6);
    EXPECT_FLOAT_EQ(GetMoment(image, IM::MAXIMUM).value, -2e30f);
    EXPECT_NEAR(GetMoment(image, IM::MAXIMUM_COORDINATE).value, 1e9 + 2e6, 128);
}

TEST_F(MomentValueTest, MedianCoordinateAlongAReversedVelocityAxisSkipsMaskedChannels) {
    // Channel 1 is masked and adds nothing, as in {1, 0, 3}: half of 4 is a third of the way into channel 2, at pixel 1.5 + 1 / 3.
    // Radio velocity is linear in frequency, so the velocity is that of the frequency at that pixel.
    double rest_frequency(1e9), cdelt(-1e6);
    auto image = MakeCube({1, 5, 3}, rest_frequency, cdelt, rest_frequency);
    casacore::ArrayLattice<casacore::Bool> mask(image->shape());
    mask.set(true);
    mask.putAt(false, casacore::IPosition(3, 0, 0, 1));
    image->attachMask(mask);
    auto moment = GetMoment(image, IM::MEDIAN_COORDINATE, {0.5, 10});
    EXPECT_TRUE(moment.mask);
    double pixel = 1.5 + 1.0 / 3;
    EXPECT_NEAR(moment.value, -casacore::C::c / 1000 * pixel * cdelt / rest_frequency, 1e-3);
    EXPECT_EQ(moment.unit.getName(), "km/s");
}

TEST_F(MomentValueTest, MedianCoordinateStaysInTheChannelWhereRoundingReachesHalf) {
    // In double precision 1 + small rounds up to 1 + 2^-52, which is half of the total 2 + 2^-51, although small is only 0.72 of
    // 2^-52. The interpolation would then go 1.39 of the way through channel 1.
    float small = 1.6e-16f;
    float step = std::ldexp(1.0f, -52);
    auto image = MakeCube({1, small, step, 1}, 1e9, 1e6);
    auto moment = GetMoment(image, IM::MEDIAN_COORDINATE, {}, {1e-30f, 1e-29f});
    EXPECT_TRUE(moment.mask);
    EXPECT_GE(moment.value, 1e9 + 0.5e6 - 128);
    EXPECT_LE(moment.value, 1e9 + 1.5e6 + 128);
}
