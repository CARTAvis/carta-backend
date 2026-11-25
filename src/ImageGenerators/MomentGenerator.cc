/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "MomentGenerator.h"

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

                    SetMomentImageLogger(moment_request, region_state, stokes);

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

    // Reset the sub-image
    _sub_image.reset(new casacore::SubImage<casacore::Float>(*_image, image_region));

    casacore::LogOrigin log("MomentGenerator", "MomentGenerator", WHERE);
    casacore::LogIO os(log);

    // Make an ImageMoments object and overwrite the output file if it already exists
    _image_moments.reset(new IM(casacore::SubImage<casacore::Float>(*_sub_image), os, this, true));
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

void MomentGenerator::SetMomentImageLogger(
    const CARTA::MomentRequest& moment_request, const RegionState& region_state, const std::string& stokes) {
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

    // The selected subimage has local pixel coordinates, including for cropped computed Stokes cubes.
    const auto& sub_image = *_sub_image;
    auto coord_sys = sub_image.coordinates();
    std::string system = moment_request.spectral_system();
    if (system.empty() && coord_sys.hasSpectralAxis()) {
        const auto native_system = coord_sys.spectralCoordinate().frequencySystem(true);
        if (native_system != casacore::MFrequency::Undefined) {
            system = casacore::MFrequency::showType(native_system);
        }
    }
    std::string system_info = fmt::format("System: {}\n", system.empty() ? "Unknown" : system);

    const std::string frequency_unit = "GHz";
    std::string rest_frequency_info = moment_request.rest_freq() > 0
                                          ? fmt::format("Rest Frequency: {:.6f} {}\n", moment_request.rest_freq() / 1e9, frequency_unit)
                                          : "Rest Frequency: Unknown\n";

    // Derive all spectral ranges from the same channel endpoints.
    int z_min = moment_request.spectral_range().min();
    int z_max = moment_request.spectral_range().max();
    std::string spectral_range = fmt::format("Channel range: [{}, {}]\n", z_min, z_max);
    if (coord_sys.hasSpectralAxis()) {
        auto spectral_coord = coord_sys.spectralCoordinate();
        casacore::MFrequency::Types requested_system = casacore::MFrequency::Undefined;
        const bool has_requested_system = !moment_request.spectral_system().empty();
        const bool valid_requested_system = !has_requested_system || ParseSpectralSystem(system, requested_system);
        bool conversion_set = !has_requested_system || (valid_requested_system && requested_system == spectral_coord.frequencySystem(true));
        casacore::String conversion_error;
        if (!valid_requested_system) {
            conversion_error = "Invalid spectral system: " + system;
        } else if (!conversion_set) {
            const auto& obs_info = coord_sys.obsInfo();
            const bool use_explicit_position =
                coord_sys.hasDirectionCoordinate() && obs_info.isTelescopePositionSet() && obs_info.obsDate().getValue().get() > 0;
            if (!use_explicit_position &&
                coord_sys.setSpectralConversion(conversion_error, casacore::MFrequency::showType(requested_system))) {
                spectral_coord = coord_sys.spectralCoordinate();
                conversion_set = true;
            } else if (coord_sys.hasDirectionCoordinate()) {
                const auto needs_only_direction = [](casacore::MFrequency::Types type) {
                    return type == casacore::MFrequency::LSRK || type == casacore::MFrequency::LSRD || type == casacore::MFrequency::BARY;
                };
                if (use_explicit_position ||
                    (needs_only_direction(spectral_coord.frequencySystem()) && needs_only_direction(requested_system))) {
                    // Prefer supplied observing metadata over telescope-table positions; LSR/BARY need only direction.
                    casacore::MDirection direction;
                    const auto& direction_coord = coord_sys.directionCoordinate();
                    conversion_set = direction_coord.toWorld(direction, direction_coord.referencePixel()) &&
                                     spectral_coord.setReferenceConversion(
                                         requested_system, obs_info.obsDate(), obs_info.telescopePosition(), direction);
                    if (!conversion_set && conversion_error.empty()) {
                        conversion_error = "Cannot convert spectral system with the supplied observing metadata";
                    }
                }
            }
        }
        if (conversion_set) {
            casacore::Vector<casacore::String> spectral_units(1);
            spectral_units[0] = frequency_unit;
            spectral_coord.setWorldAxisUnits(spectral_units);
            casacore::Vector<double> frequencies(2);
            const auto last_channel = sub_image.shape()(coord_sys.spectralAxisNumber()) - 1;
            if (spectral_coord.toWorld(frequencies[0], 0) && spectral_coord.toWorld(frequencies[1], last_channel)) {
                const auto append_range = [&](const std::string& label, const casacore::Vector<double>& values, const std::string& unit,
                                              const char* number_format = "{:.4f}") {
                    spectral_range += fmt::format("{} range: [{}, {}]({})\n", label, fmt::format(number_format, values[0]),
                        fmt::format(number_format, values[1]), unit);
                };
                append_range("Frequency", frequencies, frequency_unit, "{:.6f}");

                const std::string velocity_unit = "km/s";
                casacore::Vector<double> velocities;
                if (spectral_coord.restFrequency() > 0) {
                    if (spectral_coord.setVelocity(velocity_unit, casacore::MDoppler::RADIO) &&
                        spectral_coord.frequencyToVelocity(velocities, frequencies)) {
                        append_range("Radio velocity", velocities, velocity_unit);
                    }
                    if (spectral_coord.setVelocity(velocity_unit, casacore::MDoppler::OPTICAL) &&
                        spectral_coord.frequencyToVelocity(velocities, frequencies)) {
                        append_range("Optical velocity", velocities, velocity_unit);
                    }
                }

                const std::string wavelength_unit = "mm";
                spectral_coord.setWavelengthUnit(wavelength_unit);
                casacore::Vector<double> wavelengths;
                if (spectral_coord.frequencyToWavelength(wavelengths, frequencies)) {
                    append_range("Vacuum wavelength", wavelengths, wavelength_unit, "{:.6E}");
                }
                if (spectral_coord.frequencyToAirWavelength(wavelengths, frequencies)) {
                    append_range("Air wavelength", wavelengths, wavelength_unit, "{:.6E}");
                }
            }
        } else {
            spectral_range += fmt::format("Spectral ranges unavailable: {}\n", conversion_error);
        }
    }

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
                    << input_image << region_info << system_info << rest_frequency_info << spectral_range << stokes_info << mask_info
                    << casacore::LogIO::POST;
}
