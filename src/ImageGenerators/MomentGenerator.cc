/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "MomentGenerator.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include <casacore/coordinates/Coordinates/DirectionCoordinate.h>

#include "../Logger/Logger.h"
#include "ImageGenerator.h"
#include "Util/Casacore.h"

using namespace carta;

using IM = ImageMoments<casacore::Float>;

MomentGenerator::MomentGenerator(const casacore::String& filename, std::shared_ptr<casacore::ImageInterface<float>> image)
    : _filename(filename), _image(image), _sub_image(nullptr), _image_moments(nullptr), _success(false), _cancel(false) {
    SetMomentTypeMaps();
}

bool MomentGenerator::CalculateMoments(int file_id, const casacore::ImageRegion& image_region, int spectral_axis, int stokes_axis,
    int name_index, const GeneratorProgressCallback& progress_callback, const CARTA::MomentRequest& moment_request,
    CARTA::MomentResponse& moment_response, std::vector<GeneratedImage>& collapse_results, const RegionState& region_state,
    const std::string& stokes) {
    _spectral_axis = spectral_axis;
    _stokes_axis = stokes_axis;
    _progress_callback = progress_callback;
    _success = false;
    _cancel = false;

    // Save request settings
    SetMomentAxis(moment_request);
    SetPixelRange(moment_request);
    SetMomentTypes(moment_request);
    SetRestFrequency(moment_request);

    // Save image rest frequency for restore
    double image_rest_freq = _image->coordinates().spectralCoordinate().restFrequency(); // Hz

    // Calculate moments
    try {
        // Reset an ImageMoments rest frequency and subimage
        ResetImageMoments(image_region);

        // Start the timer
        _start_time = std::chrono::high_resolution_clock::now();

        // Reset the first progress report
        _first_report_made = false;

        if (!_image_moments->setMoments(_moments)) {
            _error_msg = _image_moments->errorMessage();
        } else {
            if (!_image_moments->setMomentAxis(_axis)) {
                _error_msg = _image_moments->errorMessage();
            } else {
                casacore::Bool do_temp = true;
                casacore::Bool remove_axis = false;
                casacore::String file_base_name = GetInputFileName() + ".moment";
                try {
                    _image_moments->setInExCludeRange(_include_pix, _exclude_pix);

                    // Do calculations and save collapse results in the memory
                    auto result_images = _image_moments->createMoments(do_temp, file_base_name, remove_axis);

                    SetMomentImageLogger(moment_request, image_region, region_state, stokes);

                    for (int i = 0; i < result_images.size(); ++i) {
                        // Set temp moment file name
                        int moment_type = _moments[i];
                        std::string moment_suffix = GetMomentSuffix(moment_type);
                        std::string out_file_name = std::string(file_base_name) + "." + moment_suffix;

                        if (name_index > 0) {
                            out_file_name += std::to_string(name_index);
                        }

                        // Fill results
                        std::shared_ptr<casacore::ImageInterface<casacore::Float>> moment_image =
                            dynamic_pointer_cast<casacore::ImageInterface<casacore::Float>>(result_images[i]);

                        // Add moment requests info to an image header as the HISTORY key
                        moment_image->appendLog(_logger);
                        collapse_results.push_back(GeneratedImage(out_file_name, moment_image));
                    }
                    _success = true;
                } catch (const AipsError& x) {
                    _error_msg = x.getMesg();
                }
            }
        }
    } catch (AipsError& error) {
        _error_msg = error.getMesg();
    }

    // Restore original rest frequency
    SetImageRestFrequency(image_rest_freq);

    // Set is the moment calculation successful or not
    moment_response.set_success(IsSuccess());

    // Set the moment calculation is cancelled or not
    moment_response.set_cancel(IsCancelled());

    // Get error message if any
    moment_response.set_message(GetErrorMessage());

    return !collapse_results.empty();
}

void MomentGenerator::StopCalculation() {
    if (_image_moments) {
        _image_moments->StopCalculation();
        _cancel = true;
    }
}

void MomentGenerator::SetMomentAxis(const CARTA::MomentRequest& moment_request) {
    if (moment_request.axis() == CARTA::MomentAxis::SPECTRAL) {
        _axis = _spectral_axis;
    } else if (moment_request.axis() == CARTA::MomentAxis::STOKES) {
        _axis = _stokes_axis;
    } else {
        spdlog::error("Unsupported moment axis: {}", moment_request.axis());
    }
}

void MomentGenerator::SetMomentTypes(const CARTA::MomentRequest& moment_request) {
    int moments_size(moment_request.moments_size());

    // Check whether to remove the median coordinate moment type
    bool remove_median_coord(false);
    for (int i = 0; i < moments_size; ++i) {
        if (moment_request.moments(i) == CARTA::Moment::MEDIAN_COORDINATE) {
            if (((_include_pix.size() == 2) && (_include_pix[0] * _include_pix[1] < 0)) || (_include_pix.empty() && _exclude_pix.empty())) {
                remove_median_coord = true;
                break;
            }
        }
    }

    if (remove_median_coord && moments_size > 0) {
        _moments.resize(moments_size - 1);
    } else {
        _moments.resize(moments_size);
    }

    // Fill moment types to calculate
    for (int i = 0, j = 0; i < moments_size; ++i) {
        if (moment_request.moments(i) != CARTA::Moment::MEDIAN_COORDINATE || !remove_median_coord) {
            _moments[j++] = GetMomentMode(moment_request.moments(i));
        }
    }
}

void MomentGenerator::SetPixelRange(const CARTA::MomentRequest& moment_request) {
    // Set include or exclude pixel range
    CARTA::MomentMask moment_mask = moment_request.mask();
    float pixel_min(moment_request.pixel_range().min());
    float pixel_max(moment_request.pixel_range().max());

    if (pixel_max < pixel_min) {
        float tmp = pixel_max;
        pixel_max = pixel_min;
        pixel_min = tmp;
    }

    if (moment_mask == CARTA::MomentMask::Include) {
        _include_pix.resize(2);
        _include_pix[0] = pixel_min;
        _include_pix[1] = pixel_max;
        // Clear the exclusive array
        _exclude_pix.resize(0);
    } else if (moment_mask == CARTA::MomentMask::Exclude) {
        _exclude_pix.resize(2);
        _exclude_pix[0] = pixel_min;
        _exclude_pix[1] = pixel_max;
        // Clear the inclusive array
        _include_pix.resize(0);
    } else {
        // Clear inclusive and exclusive array
        _include_pix.resize(0);
        _exclude_pix.resize(0);
    }
}

void MomentGenerator::SetRestFrequency(const CARTA::MomentRequest& moment_request) {
    _rest_frequency = moment_request.rest_freq(); // Hz
}

void MomentGenerator::ResetImageMoments(const casacore::ImageRegion& image_region) {
    // Set the requested rest frequency in the image spectral coordinate
    SetImageRestFrequency(_rest_frequency);

    // Reset the sub-image. Each subimage keeps a tabular spectral axis in a unit other than Hz, which casacore would rescale.
    _sub_image.reset(new casacore::SubImage<casacore::Float>(*_image, image_region));
    const auto blc = image_region.toLatticeRegion(_image->coordinates(), _image->shape()).slicer().start();
    FixTabularSpectralSubImage(*_image, *_sub_image, blc);
    casacore::SubImage<casacore::Float> moments_image(*_sub_image);
    FixTabularSpectralSubImage(*_sub_image, moments_image, casacore::IPosition(blc.size(), 0));

    casacore::LogOrigin log("MomentGenerator", "MomentGenerator", WHERE);
    casacore::LogIO os(log);

    // Make an ImageMoments object and overwrite the output file if it already exists
    _image_moments.reset(new IM(moments_image, os, this, true));
}

void MomentGenerator::SetImageRestFrequency(double rest_frequency) {
    auto csys = _image->coordinates();
    if (rest_frequency != csys.spectralCoordinate().restFrequency()) {
        casacore::String error;
        casacore::Quantity new_rest_freq(rest_frequency, "Hz");
        if (csys.setRestFrequency(error, new_rest_freq)) {
            _image->setCoordinateInfo(csys);
        } else {
            throw(casacore::AipsError(error));
        }
    }
}

int MomentGenerator::GetMomentMode(CARTA::Moment moment) {
    if (_moment_map.count(moment)) {
        return _moment_map[moment];
    } else {
        spdlog::error("Unknown moment mode: {}", moment);
        return -1;
    }
}

casacore::String MomentGenerator::GetMomentSuffix(casacore::Int moment) {
    auto moment_type = static_cast<IM::MomentTypes>(moment);
    if (_moment_suffix_map.count(moment_type)) {
        return _moment_suffix_map[moment_type];
    } else {
        spdlog::error("Unknown moment mode: {}", moment);
        return "";
    }
}

casacore::String MomentGenerator::GetInputFileName() {
    // Store moment images in a temporary folder
    casacore::String result(_filename);
    size_t found = result.find_last_of("/");
    if (found) {
        result.replace(0, found + 1, "");
    }
    return result;
}

bool MomentGenerator::IsSuccess() const {
    return _success;
}

bool MomentGenerator::IsCancelled() const {
    return _cancel;
}

casacore::String MomentGenerator::GetErrorMessage() const {
    return _error_msg;
}

void MomentGenerator::setStepCount(int count) {
    // Initialize the progress parameters
    _total_steps = count;
    _progress = 0.0;
    _pre_progress = 0.0;
}

void MomentGenerator::setStepsCompleted(int count) {
    _progress = (float)count / _total_steps;
    if (_progress > 1.0) {
        _progress = 1.0;
    }

    if (!_first_report_made) {
        auto current_time = std::chrono::high_resolution_clock::now();
        auto dt = std::chrono::duration<double, std::milli>(current_time - _start_time).count();
        if (dt >= FIRST_PROGRESS_AFTER_MILLI_SECS) {
            _progress_callback(_progress);
            _first_report_made = true;
        }
    }

    // Update the progress report every percent
    if ((_progress - _pre_progress) >= PROGRESS_REPORT_INTERVAL) {
        _progress_callback(_progress);
        _pre_progress = _progress;
        if (!_first_report_made) {
            _first_report_made = true;
        }
    }
}

void MomentGenerator::done() {}

inline void MomentGenerator::SetMomentTypeMaps() {
    _moment_map[CARTA::Moment::MEAN_OF_THE_SPECTRUM] = IM::AVERAGE;
    _moment_map[CARTA::Moment::INTEGRATED_OF_THE_SPECTRUM] = IM::INTEGRATED;
    _moment_map[CARTA::Moment::INTENSITY_WEIGHTED_COORD] = IM::WEIGHTED_MEAN_COORDINATE;
    _moment_map[CARTA::Moment::INTENSITY_WEIGHTED_DISPERSION_OF_THE_COORD] = IM::WEIGHTED_DISPERSION_COORDINATE;
    _moment_map[CARTA::Moment::MEDIAN_OF_THE_SPECTRUM] = IM::MEDIAN;
    _moment_map[CARTA::Moment::MEDIAN_COORDINATE] = IM::MEDIAN_COORDINATE;
    _moment_map[CARTA::Moment::STD_ABOUT_THE_MEAN_OF_THE_SPECTRUM] = IM::STANDARD_DEVIATION;
    _moment_map[CARTA::Moment::RMS_OF_THE_SPECTRUM] = IM::RMS;
    _moment_map[CARTA::Moment::ABS_MEAN_DEVIATION_OF_THE_SPECTRUM] = IM::ABS_MEAN_DEVIATION;
    _moment_map[CARTA::Moment::MAX_OF_THE_SPECTRUM] = IM::MAXIMUM;
    _moment_map[CARTA::Moment::COORD_OF_THE_MAX_OF_THE_SPECTRUM] = IM::MAXIMUM_COORDINATE;
    _moment_map[CARTA::Moment::MIN_OF_THE_SPECTRUM] = IM::MINIMUM;
    _moment_map[CARTA::Moment::COORD_OF_THE_MIN_OF_THE_SPECTRUM] = IM::MINIMUM_COORDINATE;

    _moment_suffix_map[IM::AVERAGE] = "average";
    _moment_suffix_map[IM::INTEGRATED] = "integrated";
    _moment_suffix_map[IM::WEIGHTED_MEAN_COORDINATE] = "weighted_coord";
    _moment_suffix_map[IM::WEIGHTED_DISPERSION_COORDINATE] = "weighted_dispersion_coord";
    _moment_suffix_map[IM::MEDIAN] = "median";
    _moment_suffix_map[IM::MEDIAN_COORDINATE] = "median_coord";
    _moment_suffix_map[IM::STANDARD_DEVIATION] = "standard_deviation";
    _moment_suffix_map[IM::RMS] = "rms";
    _moment_suffix_map[IM::ABS_MEAN_DEVIATION] = "abs_mean_dev";
    _moment_suffix_map[IM::MAXIMUM] = "maximum";
    _moment_suffix_map[IM::MAXIMUM_COORDINATE] = "maximum_coord";
    _moment_suffix_map[IM::MINIMUM] = "minimum";
    _moment_suffix_map[IM::MINIMUM_COORDINATE] = "minimum_coord";
}

namespace {

casacore::String SetSpectralLogSystem(
    const casacore::CoordinateSystem& coord_sys, casacore::SpectralCoordinate& spectral_coord, casacore::MFrequency::Types requested) {
    using Frequency = casacore::MFrequency;
    if (requested == spectral_coord.frequencySystem(true)) {
        return {};
    }

    const auto native = spectral_coord.frequencySystem();
    if (requested == native) {
        // Reset an existing conversion layer when logging the native system.
        spectral_coord.setReferenceConversion(native, {}, {}, {});
        return {};
    }
    if (native == Frequency::Undefined) {
        return "Native spectral system is unknown";
    }
    if (native == Frequency::REST || requested == Frequency::REST) {
        return "Conversion to or from the source rest frame requires radial velocity";
    }
    if (!coord_sys.hasDirectionCoordinate()) {
        return "Sky direction is required for spectral system conversion";
    }

    const auto& obs_info = coord_sys.obsInfo();
    const bool needs_position = native == Frequency::TOPO || requested == Frequency::TOPO;
    const bool needs_date = needs_position || native == Frequency::GEO || requested == Frequency::GEO;
    if (needs_date && !(obs_info.obsDate().getValue().get() > 0)) {
        return "Observation date is required for spectral system conversion";
    }
    if (needs_position && !obs_info.isTelescopePositionSet()) {
        return "Observatory position is required for spectral system conversion";
    }

    // Convert into local vectors: toWorld into an MDirection uses static buffers shared across threads.
    const auto& direction_coord = coord_sys.directionCoordinate();
    casacore::Vector<double> world(2);
    if (!direction_coord.toWorld(world, direction_coord.referencePixel())) {
        return direction_coord.errorMessage();
    }
    const auto direction_units = direction_coord.worldAxisUnits();
    const casacore::MDirection direction(casacore::Quantity(world(0), direction_units(0)), casacore::Quantity(world(1), direction_units(1)),
        casacore::MDirection::Ref(direction_coord.directionType(true)));
    if (!spectral_coord.setReferenceConversion(requested, obs_info.obsDate(), obs_info.telescopePosition(), direction)) {
        return "Cannot convert spectral system with the supplied observing metadata";
    }
    return {};
}

// Decimal places that tell apart a value and its neighbour one channel away, at least `minimum`.
// In scientific notation they are the digits of the mantissa.
int GetLogPrecision(double value, double neighbour, bool scientific, int minimum) {
    const double step = std::abs(neighbour - value);
    if (!std::isfinite(value) || !std::isfinite(step) || step == 0) {
        return minimum;
    }
    const double exponent = scientific && value != 0 ? std::floor(std::log10(std::abs(value))) : 0;
    const double precision = std::ceil(exponent - std::log10(step));
    return std::clamp(static_cast<int>(precision), minimum, 12);
}

// Values hold the two channel endpoints, then the neighbour of each one channel inwards.
std::string FormatLogRange(
    const std::string& label, const std::vector<double>& values, const std::string& unit, bool scientific, int minimum_precision) {
    const int precision = std::max(GetLogPrecision(values[0], values[2], scientific, minimum_precision),
        GetLogPrecision(values[1], values[3], scientific, minimum_precision));
    if (scientific) {
        return fmt::format("{} range: [{:.{}E}, {:.{}E}]({})\n", label, values[0], precision, values[1], precision, unit);
    }
    return fmt::format("{} range: [{:.{}f}, {:.{}f}]({})\n", label, values[0], precision, values[1], precision, unit);
}

struct SpectralLog {
    std::string system;
    std::string note;
    std::string ranges;
};

// Channels are pixels of the image that the coordinate system belongs to.
SpectralLog GetSpectralLog(const casacore::CoordinateSystem& coord_sys, double first_channel, double last_channel,
    const std::string& requested_system, double rest_frequency) {
    SpectralLog log;
    auto spectral_coord = coord_sys.spectralCoordinate();
    if (!requested_system.empty()) {
        casacore::MFrequency::Types requested;
        casacore::String error = ParseSpectralSystem(requested_system, requested)
                                     ? SetSpectralLogSystem(coord_sys, spectral_coord, requested)
                                     : casacore::String("Unknown spectral system");
        if (!error.empty()) {
            // Log the ranges in the image's own system instead, with the reason.
            spectral_coord = coord_sys.spectralCoordinate();
            log.note = fmt::format("Requested system {} unavailable: {}\n", requested_system, error);
        }
    }
    log.system = GetSpectralSystemName(spectral_coord.frequencySystem(true));

    const double inwards = last_channel > first_channel ? 1 : -1;
    const std::vector<double> pixels = {first_channel, last_channel, first_channel + inwards, last_channel - inwards};

    // Convert in the axis's own unit, then to Hz.
    const casacore::Unit axis_unit(spectral_coord.worldAxisUnits()(0));
    casacore::Vector<double> frequencies(pixels.size());
    for (size_t i = 0; i < pixels.size(); ++i) {
        double world;
        if (!spectral_coord.toWorld(world, pixels[i]) || !std::isfinite(world)) {
            log.ranges = "Spectral ranges unavailable: cannot convert channel endpoints to frequency\n";
            return log;
        }
        frequencies[i] = casacore::Quantity(world, axis_unit).getValue("Hz");
    }

    std::vector<double> values(frequencies.begin(), frequencies.end());
    std::transform(values.begin(), values.end(), values.begin(), [](double frequency) { return frequency / 1e9; });
    log.ranges = FormatLogRange("Frequency", values, "GHz", false, 6);

    // A linear coordinate in Hz gives velocities and wavelengths with casacore's own formulas.
    casacore::SpectralCoordinate converter(casacore::MFrequency::LSRK, 1e9, 1, 0, rest_frequency > 0 ? rest_frequency : 0);
    casacore::Vector<double> converted;
    if (rest_frequency > 0) {
        const std::string velocity_unit = "km/s";
        if (converter.setVelocity(velocity_unit, casacore::MDoppler::RADIO) && converter.frequencyToVelocity(converted, frequencies)) {
            log.ranges += FormatLogRange("Radio velocity", converted.tovector(), velocity_unit, false, 4);
        }
        if (converter.setVelocity(velocity_unit, casacore::MDoppler::OPTICAL) && converter.frequencyToVelocity(converted, frequencies)) {
            log.ranges += FormatLogRange("Optical velocity", converted.tovector(), velocity_unit, false, 4);
        }
    }

    const std::string wavelength_unit = "mm";
    converter.setWavelengthUnit(wavelength_unit);
    if (converter.frequencyToWavelength(converted, frequencies)) {
        log.ranges += FormatLogRange("Vacuum wavelength", converted.tovector(), wavelength_unit, true, 6);
    }
    if (converter.frequencyToAirWavelength(converted, frequencies)) {
        log.ranges += FormatLogRange("Air wavelength", converted.tovector(), wavelength_unit, true, 6);
    }
    return log;
}

} // namespace

void MomentGenerator::SetMomentImageLogger(const CARTA::MomentRequest& moment_request, const casacore::ImageRegion& image_region,
    const RegionState& region_state, const std::string& stokes) {
    // Clear the logger
    _logger.clear();

    // Set input image info
    std::string input_image = fmt::format("Input image: {}\n", GetInputFileName());

    // Set region info
    auto control_points = region_state.control_points;
    std::string region_info;
    if (region_state.type == CARTA::RegionType::RECTANGLE) {
        region_info = "Region: rotbox[";
    } else if (region_state.type == CARTA::RegionType::ELLIPSE) {
        region_info = "Region: ellipse[";
    } else if (region_state.type == CARTA::RegionType::POLYGON) {
        region_info = "Region: poly[";
    }

    for (auto point : control_points) {
        if (region_info.back() == ']') {
            region_info += ", ";
        }
        region_info += fmt::format("[{:.4f}pix, {:.4f}pix]", point.x(), point.y());
    }

    if (region_state.type == CARTA::RegionType::POLYGON) {
        region_info += "]\n";
    } else {
        region_info += fmt::format(", {:.4f}deg]\n", region_state.rotation);
    }

    const auto rest_frequency = moment_request.rest_freq();
    const std::string rest_frequency_info =
        rest_frequency > 0 ? fmt::format("Rest Frequency: {:.6f} GHz\n", rest_frequency / 1e9) : "Rest Frequency: Unknown\n";

    // Derive all spectral ranges from the same channel endpoints.
    int z_min = moment_request.spectral_range().min();
    int z_max = moment_request.spectral_range().max();
    std::string channel_range = fmt::format("Channel range: [{}, {}]\n", z_min, z_max);
    SpectralLog spectral_log{"Unknown"};
    const auto& coord_sys = _image->coordinates();
    if (coord_sys.hasSpectralAxis()) {
        try {
            // Read the endpoints from the image's own coordinate: a subimage of a tabular axis in GHz reports
            // Hz while it returns GHz. The selected channels are those of the image, as for cropped computed Stokes.
            const auto spectral_axis = coord_sys.spectralAxisNumber();
            const auto slicer = image_region.toLatticeRegion(coord_sys, _image->shape()).slicer();
            spectral_log = GetSpectralLog(
                coord_sys, slicer.start()(spectral_axis), slicer.end()(spectral_axis), moment_request.spectral_system(), rest_frequency);
        } catch (const casacore::AipsError& error) {
            spectral_log.ranges = fmt::format("Spectral ranges unavailable: {}\n", error.getMesg());
        }
    }
    std::string spectral_info = fmt::format(
        "System: {}\n{}{}{}{}", spectral_log.system, spectral_log.note, rest_frequency_info, channel_range, spectral_log.ranges);

    // Set mask info
    float pixel_min = moment_request.pixel_range().min();
    float pixel_max = moment_request.pixel_range().max();
    std::string mask_info("Mask: ");
    if (moment_request.mask() == CARTA::Include) {
        mask_info += fmt::format("include pixels [{:.4f}, {:.4f}]({})\n", pixel_min, pixel_max, _image->units().getName());
    } else if (moment_request.mask() == CARTA::Exclude) {
        mask_info += fmt::format("exclude pixels [{:.4f}, {:.4f}]({})\n", pixel_min, pixel_max, _image->units().getName());
    } else {
        mask_info += "none\n";
    }

    // Set stokes info
    std::string stokes_info = fmt::format("Polarization: {}\n", stokes);

    // Set the new logger
    _logger.logio() << "CARTA MOMENT MAP GENERATOR LOG\n"
                    << input_image << region_info << spectral_info << stokes_info << mask_info << casacore::LogIO::POST;
}
