/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include <gtest/gtest.h>

#include <regex>

#include "ImageData/PolarizationCalculator.h"
#include "ImageGenerators/ImageMoments.h"
#include "ImageGenerators/MomentGenerator.h"
#include "Logger/Logger.h"
#include "Util/Casacore.h"

#include <casacore/coordinates/Coordinates/CoordinateUtil.h>
#include <casacore/coordinates/Coordinates/DirectionCoordinate.h>
#include <casacore/coordinates/Coordinates/LinearCoordinate.h>
#include <casacore/coordinates/Coordinates/StokesCoordinate.h>
#include <casacore/fits/FITS/FITSSpectralUtil.h>
#include <casacore/images/Images/PagedImage.h>
#include <casacore/images/Images/TempImage.h>
#include <casacore/lattices/LRegions/LCBox.h>
#include <casacore/measures/Measures/MCFrequency.h>
#include <casacore/measures/Measures/MeasConvert.h>
#include <casacore/measures/Measures/MeasFrame.h>
#include <casacore/measures/Measures/MeasTable.h>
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

namespace {

std::string GetMomentHistory(std::shared_ptr<casacore::ImageInterface<float>> image, const CARTA::MomentRequest& request,
    const casacore::ImageRegion& image_region, std::shared_ptr<casacore::ImageInterface<float>>* moment_image = nullptr) {
    RegionState region;
    region.type = CARTA::RegionType::RECTANGLE;
    region.control_points.resize(2);
    region.control_points[0].set_x(0.5f);
    region.control_points[0].set_y(0.5f);
    region.control_points[1].set_x(2);
    region.control_points[1].set_y(2);

    MomentGenerator generator("test.fits", image);
    CARTA::MomentResponse response;
    std::vector<GeneratedImage> results;
    const auto spectral_axis = image->coordinates().spectralAxisNumber();
    EXPECT_TRUE(generator.CalculateMoments(
        0, image_region, spectral_axis, -1, 0, [](float) {}, request, response, results, region, "I"))
        << response.message();
    if (results.size() != 1) {
        ADD_FAILURE() << "Expected one moment image, got " << results.size();
        return {};
    }

    if (moment_image) {
        *moment_image = results[0].image;
    }

    std::string history;
    const auto& logger = results[0].image->logger();
    for (auto iter = logger.begin(); iter != logger.end(); ++iter) {
        history += iter->message();
    }
    return history;
}

CARTA::MomentRequest MakeMomentRequest(int first_channel, int last_channel, double rest_frequency, const std::string& system) {
    CARTA::MomentRequest request;
    request.set_axis(CARTA::MomentAxis::SPECTRAL);
    request.add_moments(CARTA::Moment::MEAN_OF_THE_SPECTRUM);
    request.mutable_spectral_range()->set_min(first_channel);
    request.mutable_spectral_range()->set_max(last_channel);
    request.set_rest_freq(rest_frequency);
    request.set_spectral_system(system);
    return request;
}

// Vacuum and air wavelengths in mm, with the refractive index of Greisen et al. (2006), as FITS defines it.
std::pair<double, double> GetWavelengths(double frequency) {
    const double vacuum = casacore::C::c / frequency * 1e3;
    return {vacuum, vacuum / casacore::FITSSpectralUtil::refractiveIndex(vacuum * 1e3)};
}

// The frequency of the first channel of an image, in Hz.
double GetFirstFrequency(const casacore::ImageInterface<float>& image) {
    const auto& spectral_coordinate = image.coordinates().spectralCoordinate();
    double world;
    EXPECT_TRUE(spectral_coordinate.toWorld(world, 0));
    return casacore::Quantity(world, spectral_coordinate.worldAxisUnits()(0)).getValue("Hz");
}

// The two endpoints of a logged range, such as "Frequency range: [a, b](GHz)".
std::pair<std::string, std::string> GetLoggedRange(const std::string& history, const std::string& label) {
    std::smatch match;
    if (!std::regex_search(history, match, std::regex(label + R"( range: \[([^,\]]+), ([^\]]+)\])"))) {
        return {};
    }
    return {match[1], match[2]};
}

} // namespace

struct MomentLogCase {
    casacore::MFrequency::Types native_system;
    std::string requested_system;
    // Undefined when the requested system is unavailable: the ranges are then in the image's own system.
    casacore::MFrequency::Types expected_system;
    double rest_frequency = 230538000000.0;
    bool has_direction = true;
    bool has_observing_metadata = false;
    std::string telescope = "CUSTOM-OBSERVATORY";
    int channel_offset = 0;
    casacore::MFrequency::Types initial_system = casacore::MFrequency::Undefined;
    int first_channel = 0; // First channel of the moment region, out of four
};

class MomentSystemLogTest : public MomentTest, public ::testing::WithParamInterface<MomentLogCase> {};

TEST_P(MomentSystemLogTest, ComputesSpectralRangesWithAvailableMetadata) {
    const auto& test_case = GetParam();
    const casacore::IPosition shape(3, 2, 2, 4);
    auto coordinates = casacore::CoordinateUtil::defaultCoords3D();
    ASSERT_FALSE(coordinates.obsInfo().isTelescopePositionSet());
    ASSERT_EQ(coordinates.obsInfo().obsDate().getValue().get(), 0);
    casacore::SpectralCoordinate spectral_coordinate(test_case.native_system, 100e9, 1e9, -test_case.channel_offset, 230538000000.0);
    if (test_case.initial_system != casacore::MFrequency::Undefined) {
        ASSERT_TRUE(spectral_coordinate.setReferenceConversion(test_case.initial_system, {}, {}, {}));
    }
    if (test_case.has_direction) {
        ASSERT_TRUE(coordinates.replaceCoordinate(spectral_coordinate, coordinates.findCoordinate(casacore::Coordinate::SPECTRAL)));
    } else {
        coordinates = casacore::CoordinateSystem();
        coordinates.addCoordinate(casacore::LinearCoordinate(2));
        coordinates.addCoordinate(spectral_coordinate);
    }
    if (test_case.has_observing_metadata) {
        auto obs_info = coordinates.obsInfo();
        casacore::MPosition position;
        ASSERT_TRUE(casacore::MeasTable::Observatory(position, "ALMA"));
        obs_info.setTelescope(test_case.telescope);
        obs_info.setTelescopePosition(position);
        obs_info.setObsDate(casacore::MEpoch(casacore::Quantity(60000, "d")));
        coordinates.setObsInfo(obs_info);
    }
    auto image = std::make_shared<casacore::TempImage<float>>(casacore::TiledShape(shape), coordinates);
    image->set(1.0f);

    const auto spectral_axis = coordinates.spectralAxisNumber();
    casacore::IPosition blc(shape.size(), 0);
    casacore::IPosition trc(shape - 1);
    blc(spectral_axis) = test_case.first_channel;
    const auto request = MakeMomentRequest(test_case.channel_offset + test_case.first_channel, test_case.channel_offset + 3,
        test_case.rest_frequency, test_case.requested_system);
    const auto history = GetMomentHistory(image, request, casacore::ImageRegion(casacore::LCBox(blc, trc, shape)));

    const bool unavailable = test_case.expected_system == casacore::MFrequency::Undefined;
    const auto own_system =
        test_case.initial_system != casacore::MFrequency::Undefined ? test_case.initial_system : test_case.native_system;
    const auto logged_system = unavailable ? own_system : test_case.expected_system;
    EXPECT_NE(history.find("System: " + GetSpectralSystemName(logged_system) + "\n"), std::string::npos) << history;
    const auto note = "Requested system " + test_case.requested_system + " unavailable: ";
    EXPECT_EQ(history.find(note) != std::string::npos, unavailable) << history;
    EXPECT_NE(history.find(test_case.rest_frequency > 0 ? fmt::format("Rest Frequency: {:.6f} GHz\n", test_case.rest_frequency / 1e9)
                                                        : "Rest Frequency: Unknown\n"),
        std::string::npos)
        << history;
    EXPECT_NE(history.find(fmt::format("Channel range: [{}, {}]\n", request.spectral_range().min(), request.spectral_range().max())),
        std::string::npos)
        << history;
    EXPECT_EQ(history.find("Spectral ranges unavailable"), std::string::npos) << history;

    double first_frequency = (100 + test_case.channel_offset + test_case.first_channel) * 1e9;
    double last_frequency = (103 + test_case.channel_offset) * 1e9;
    if (logged_system != test_case.native_system && logged_system != casacore::MFrequency::Undefined) {
        // Independent measure conversion supplies the expected endpoints in the logged system.
        casacore::MDirection direction;
        const auto& direction_coordinate = coordinates.directionCoordinate();
        ASSERT_TRUE(direction_coordinate.toWorld(direction, direction_coordinate.referencePixel()));
        casacore::MeasFrame frame(direction);
        if (test_case.has_observing_metadata) {
            frame.set(coordinates.obsInfo().obsDate());
            frame.set(coordinates.obsInfo().telescopePosition());
        }
        casacore::MFrequency::Convert converter(
            casacore::MFrequency::Ref(test_case.native_system, frame), casacore::MFrequency::Ref(logged_system, frame));
        first_frequency = converter(casacore::Quantity(first_frequency, "Hz")).getValue().getValue();
        last_frequency = converter(casacore::Quantity(last_frequency, "Hz")).getValue().getValue();
    }
    EXPECT_NE(history.find(fmt::format("Frequency range: [{:.6f}, {:.6f}](GHz)\n", first_frequency / 1e9, last_frequency / 1e9)),
        std::string::npos)
        << history;
    if (test_case.rest_frequency > 0) {
        const double c_velocity = casacore::C::c / 1e3;
        const double rest = test_case.rest_frequency;
        EXPECT_NE(history.find(fmt::format("Radio velocity range: [{:.4f}, {:.4f}](km/s)\n", c_velocity * (1 - first_frequency / rest),
                      c_velocity * (1 - last_frequency / rest))),
            std::string::npos)
            << history;
        EXPECT_NE(history.find(fmt::format("Optical velocity range: [{:.4f}, {:.4f}](km/s)\n", c_velocity * (rest / first_frequency - 1),
                      c_velocity * (rest / last_frequency - 1))),
            std::string::npos)
            << history;
    } else {
        EXPECT_EQ(history.find("Radio velocity range: "), std::string::npos);
        EXPECT_EQ(history.find("Optical velocity range: "), std::string::npos);
    }
    const auto [first_vacuum, first_air] = GetWavelengths(first_frequency);
    const auto [last_vacuum, last_air] = GetWavelengths(last_frequency);
    EXPECT_NE(history.find(fmt::format("Vacuum wavelength range: [{:.6E}, {:.6E}](mm)\n", first_vacuum, last_vacuum)), std::string::npos)
        << history;
    EXPECT_NE(history.find(fmt::format("Air wavelength range: [{:.6E}, {:.6E}](mm)\n", first_air, last_air)), std::string::npos) << history;
}

INSTANTIATE_TEST_SUITE_P(SpectralSystems, MomentSystemLogTest,
    ::testing::Values(MomentLogCase{casacore::MFrequency::LSRK, "LSRK", casacore::MFrequency::LSRK},
        MomentLogCase{casacore::MFrequency::LSRK, "LSRD", casacore::MFrequency::LSRD},
        MomentLogCase{casacore::MFrequency::LSRD, "LSRK", casacore::MFrequency::LSRK},
        MomentLogCase{casacore::MFrequency::LSRK, "BARYCENT", casacore::MFrequency::BARY},
        MomentLogCase{casacore::MFrequency::LSRK, "BARY", casacore::MFrequency::BARY},
        MomentLogCase{casacore::MFrequency::LSRK, "TOPOCENT", casacore::MFrequency::Undefined},
        MomentLogCase{casacore::MFrequency::TOPO, "TOPOCENT", casacore::MFrequency::TOPO},
        MomentLogCase{casacore::MFrequency::GEO, "GEOCENTR", casacore::MFrequency::GEO},
        MomentLogCase{casacore::MFrequency::GALACTO, "GALACTOC", casacore::MFrequency::GALACTO},
        MomentLogCase{casacore::MFrequency::LGROUP, "LOCALGRP", casacore::MFrequency::LGROUP},
        MomentLogCase{casacore::MFrequency::CMB, "CMBDIPOL", casacore::MFrequency::CMB},
        MomentLogCase{casacore::MFrequency::REST, "SOURCE", casacore::MFrequency::REST},
        MomentLogCase{casacore::MFrequency::BARY, "HELIOCEN", casacore::MFrequency::BARY},
        MomentLogCase{casacore::MFrequency::LSRK, "", casacore::MFrequency::LSRK},
        MomentLogCase{casacore::MFrequency::BARY, "", casacore::MFrequency::BARY},
        MomentLogCase{casacore::MFrequency::LSRK, "LSRK", casacore::MFrequency::LSRK, 0},
        MomentLogCase{casacore::MFrequency::LSRK, "LSRK", casacore::MFrequency::LSRK, 115271201800.0},
        MomentLogCase{casacore::MFrequency::TOPO, "TOPOCENT", casacore::MFrequency::TOPO, 230538000000.0, false},
        MomentLogCase{casacore::MFrequency::LSRK, "BARYCENT", casacore::MFrequency::Undefined, 230538000000.0, false},
        MomentLogCase{casacore::MFrequency::LSRK, "invalid-system", casacore::MFrequency::Undefined},
        MomentLogCase{casacore::MFrequency::LSRK, "TOPOCENT", casacore::MFrequency::TOPO, 230538000000.0, true, true},
        MomentLogCase{casacore::MFrequency::TOPO, "LSRK", casacore::MFrequency::LSRK, 230538000000.0, true, true},
        MomentLogCase{casacore::MFrequency::LSRK, "TOPOCENT", casacore::MFrequency::TOPO, 230538000000.0, true, true, "VLA"},
        MomentLogCase{casacore::MFrequency::TOPO, "BARYCENT", casacore::MFrequency::BARY, 230538000000.0, true, true, "VLA"},
        MomentLogCase{casacore::MFrequency::LSRK, "LSRK", casacore::MFrequency::LSRK, 230538000000.0, true, false, "", 2},
        MomentLogCase{casacore::MFrequency::LSRK, "LSRK", casacore::MFrequency::LSRK, 230538000000.0, true, false, "", 0,
            casacore::MFrequency::Undefined, 2},
        MomentLogCase{casacore::MFrequency::LSRK, "BARYCENT", casacore::MFrequency::BARY, 115271201800.0, true, false, "", 2,
            casacore::MFrequency::Undefined, 1},
        MomentLogCase{casacore::MFrequency::LSRK, "SOURCE", casacore::MFrequency::Undefined, 230538000000.0, true, true, "VLA"},
        MomentLogCase{casacore::MFrequency::Undefined, "LSRK", casacore::MFrequency::Undefined, 230538000000.0, true, true, "VLA"},
        MomentLogCase{casacore::MFrequency::LSRK, "LSRK", casacore::MFrequency::LSRK, 230538000000.0, false, false, "", 0,
            casacore::MFrequency::BARY}));

TEST_F(MomentTest, LogsTabularSpectralAxisInGigahertz) {
    const std::vector<double> frequencies = {100.000, 100.011, 100.024, 100.039, 100.056, 100.075, 100.096, 100.119, 100.144, 100.171};
    casacore::SpectralCoordinate spectral_coordinate(casacore::MFrequency::LSRK,
        casacore::Quantum<casacore::Vector<double>>(casacore::Vector<double>(frequencies), "GHz"), casacore::Quantity(115.2712018, "GHz"));
    ASSERT_TRUE(spectral_coordinate.setWorldAxisUnits(casacore::Vector<casacore::String>(1, "GHz")));
    auto coordinates = casacore::CoordinateUtil::defaultCoords3D();
    ASSERT_TRUE(coordinates.replaceCoordinate(spectral_coordinate, coordinates.findCoordinate(casacore::Coordinate::SPECTRAL)));
    const casacore::IPosition shape(3, 2, 2, frequencies.size());
    auto image = std::make_shared<casacore::TempImage<float>>(casacore::TiledShape(shape), coordinates);
    image->set(1.0f);

    for (const auto& [first_channel, last_channel] : std::vector<std::pair<int, int>>{{2, 5}, {0, 9}}) {
        SCOPED_TRACE(fmt::format("channels [{}, {}]", first_channel, last_channel));
        casacore::IPosition blc(3, 0, 0, first_channel);
        casacore::IPosition trc(3, 1, 1, last_channel);
        std::shared_ptr<casacore::ImageInterface<float>> moment_image;
        const auto history = GetMomentHistory(image, MakeMomentRequest(first_channel, last_channel, 115271201800.0, "LSRK"),
            casacore::ImageRegion(casacore::LCBox(blc, trc, shape)), &moment_image);
        ASSERT_TRUE(moment_image);
        // The moment image keeps the spectral coordinate of the first selected channel.
        EXPECT_NEAR(GetFirstFrequency(*moment_image), frequencies[first_channel] * 1e9, 1);
        const double first = frequencies[first_channel];
        const double last = frequencies[last_channel];
        EXPECT_NE(history.find(fmt::format("Frequency range: [{:.6f}, {:.6f}](GHz)\n", first, last)), std::string::npos) << history;
        const auto [first_vacuum, first_air] = GetWavelengths(first * 1e9);
        const auto [last_vacuum, last_air] = GetWavelengths(last * 1e9);
        EXPECT_NE(
            history.find(fmt::format("Vacuum wavelength range: [{:.6E}, {:.6E}](mm)\n", first_vacuum, last_vacuum)), std::string::npos)
            << history;
        EXPECT_NE(history.find(fmt::format("Air wavelength range: [{:.6E}, {:.6E}](mm)\n", first_air, last_air)), std::string::npos)
            << history;
        const double c_velocity = casacore::C::c / 1e3;
        EXPECT_NE(history.find(fmt::format("Radio velocity range: [{:.4f}, {:.4f}](km/s)\n", c_velocity * (1 - first / 115.2712018),
                      c_velocity * (1 - last / 115.2712018))),
            std::string::npos)
            << history;
    }
}

TEST_F(MomentTest, LogsNarrowChannelsWithDistinctEndpoints) {
    // 500 Hz channels at 1.4 GHz need more digits than the default precision.
    casacore::SpectralCoordinate spectral_coordinate(casacore::MFrequency::LSRK, 1.4e9, 500, 0, 1.4e9);
    auto coordinates = casacore::CoordinateUtil::defaultCoords3D();
    ASSERT_TRUE(coordinates.replaceCoordinate(spectral_coordinate, coordinates.findCoordinate(casacore::Coordinate::SPECTRAL)));
    const casacore::IPosition shape(3, 2, 2, 4);
    auto image = std::make_shared<casacore::TempImage<float>>(casacore::TiledShape(shape), coordinates);
    image->set(1.0f);

    const auto history = GetMomentHistory(image, MakeMomentRequest(2, 3, 1.4e9, "LSRK"),
        casacore::ImageRegion(casacore::LCBox(casacore::IPosition(3, 0, 0, 2), casacore::IPosition(3, 1, 1, 3), shape)));
    for (const std::string label : {"Frequency", "Radio velocity", "Optical velocity", "Vacuum wavelength", "Air wavelength"}) {
        SCOPED_TRACE(label);
        const auto [first, last] = GetLoggedRange(history, label);
        ASSERT_FALSE(first.empty()) << history;
        EXPECT_NE(first, last) << history;
        EXPECT_NE(std::stod(first), std::stod(last));
    }
    EXPECT_NE(history.find("Frequency range: [1.4000010, 1.4000015](GHz)\n"), std::string::npos) << history;
}

TEST_F(MomentTest, LogsComputedStokesOfTabularSpectralAxisInGigahertz) {
    // Computed Stokes images are built from subimages of the Stokes planes, cropped to a channel range.
    const std::vector<double> frequencies = {100.000, 100.011, 100.024, 100.039, 100.056, 100.075, 100.096, 100.119, 100.144, 100.171};
    casacore::SpectralCoordinate spectral_coordinate(casacore::MFrequency::LSRK,
        casacore::Quantum<casacore::Vector<double>>(casacore::Vector<double>(frequencies), "GHz"), casacore::Quantity(115.2712018, "GHz"));
    ASSERT_TRUE(spectral_coordinate.setWorldAxisUnits(casacore::Vector<casacore::String>(1, "GHz")));
    auto coordinates = casacore::CoordinateUtil::defaultCoords3D();
    ASSERT_TRUE(coordinates.replaceCoordinate(spectral_coordinate, coordinates.findCoordinate(casacore::Coordinate::SPECTRAL)));
    casacore::Vector<casacore::Int> stokes_types(4);
    stokes_types(0) = casacore::Stokes::I;
    stokes_types(1) = casacore::Stokes::Q;
    stokes_types(2) = casacore::Stokes::U;
    stokes_types(3) = casacore::Stokes::V;
    coordinates.addCoordinate(casacore::StokesCoordinate(stokes_types));
    const casacore::IPosition shape(4, 2, 2, frequencies.size(), 4);
    auto image = std::make_shared<casacore::TempImage<float>>(casacore::TiledShape(shape), coordinates);
    image->set(1.0f);

    AxesInfo axes;
    axes.x = axes.spatial_x = 0;
    axes.y = axes.spatial_y = 1;
    axes.spectral = axes.z = 2;
    axes.stokes = 3;
    DimsInfo dims;
    dims.width = 2;
    dims.height = 2;
    dims.depth = dims.num_channels = frequencies.size();
    dims.num_stokes = 4;
    const int z_from = 1;
    PolarizationCalculator calculator(image, axes, dims, AxisRange(z_from, 8), AxisRange(0, 1), AxisRange(0, 1));

    for (const auto& [name, computed] : std::vector<std::pair<std::string, std::shared_ptr<casacore::ImageInterface<float>>>>{
             {"Ptotal", calculator.ComputeTotalPolarizedIntensity()}, {"Plinear", calculator.ComputePolarizedIntensity()}}) {
        SCOPED_TRACE(name);
        ASSERT_TRUE(computed);
        const auto computed_shape = computed->shape();
        ASSERT_EQ(computed_shape(2), 8);
        // Channels 2 to 5 of the computed image are channels 3 to 6 of the image.
        casacore::IPosition blc(computed_shape.size(), 0);
        casacore::IPosition trc(computed_shape - 1);
        blc(2) = 2;
        trc(2) = 5;
        EXPECT_NEAR(GetFirstFrequency(*computed), frequencies[z_from] * 1e9, 1);
        std::shared_ptr<casacore::ImageInterface<float>> moment_image;
        const auto history = GetMomentHistory(computed, MakeMomentRequest(2, 5, 115271201800.0, "LSRK"),
            casacore::ImageRegion(casacore::LCBox(blc, trc, computed_shape)), &moment_image);
        ASSERT_TRUE(moment_image);
        EXPECT_NEAR(GetFirstFrequency(*moment_image), frequencies[z_from + 2] * 1e9, 1);
        const double first = frequencies[z_from + 2];
        const double last = frequencies[z_from + 5];
        EXPECT_NE(history.find(fmt::format("Frequency range: [{:.6f}, {:.6f}](GHz)\n", first, last)), std::string::npos) << history;
        const double c_velocity = casacore::C::c / 1e3;
        EXPECT_NE(history.find(fmt::format("Radio velocity range: [{:.4f}, {:.4f}](km/s)\n", c_velocity * (1 - first / 115.2712018),
                      c_velocity * (1 - last / 115.2712018))),
            std::string::npos)
            << history;
        const auto [first_vacuum, first_air] = GetWavelengths(first * 1e9);
        const auto [last_vacuum, last_air] = GetWavelengths(last * 1e9);
        EXPECT_NE(
            history.find(fmt::format("Vacuum wavelength range: [{:.6E}, {:.6E}](mm)\n", first_vacuum, last_vacuum)), std::string::npos)
            << history;
    }
}
