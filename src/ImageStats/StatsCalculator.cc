/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

// # StatsCalculator.cc: functions for calculating statistics and histograms

#include "StatsCalculator.h"

#include <new>

#include <casacore/casa/Arrays/ArrayMath.h>

#include "Logger/Logger.h"
#include "Util/Nan.h"

namespace carta {

void CalcBasicStats(BasicStats<float>& stats, const float* data, const size_t data_size) {
    // Calculate stats in BasicStats struct
    BasicStatsCalculator<float> mm(data, data_size);
    mm.reduce();
    stats = mm.GetStats();
}

Histogram CalcHistogram(int num_bins, const HistogramBounds& bounds, const float* data, const size_t data_size) {
    if (bounds.Invalid<float>() || data_size == 0) {
        // empty / NaN region
        return Histogram(1, HistogramBounds(0, 0), data, data_size);
    }
    return Histogram(num_bins, bounds, data, data_size);
}

namespace {

bool CalcStatsValuesOrThrow(std::map<CARTA::StatsType, std::vector<double>>& stats_values,
    const std::vector<CARTA::StatsType>& requested_stats, const casacore::ImageInterface<float>& image, bool per_channel) {
    // Use ImageStatistics to fill statistics values according to type;
    // template type matches image type
    casacore::ImageStatistics<float> image_stats(image, /*showProgress*/ false, /*forceDisk*/ false, /*clone*/ false);

    size_t result_size(1); // expected size of returned vector per stat
    if (per_channel) {     // get stats per xy plane
        casacore::Vector<int> display_axes(2);
        display_axes(0) = 0;
        display_axes(1) = 1;
        if (!image_stats.setAxes(display_axes)) {
            return false;
        }
        casacore::IPosition xy_axes(display_axes);
        result_size = image.shape().removeAxes(xy_axes).product();
    }

    // num_points used for setting stats results to NaN where num_points is zero.
    casacore::Array<casacore::Double> num_points;
    image_stats.getStatistic(num_points, casacore::LatticeStatsBase::NPTS);

    if (!num_points.empty()) {
        std::vector<double> dbl_result;           // return value in stats_value map
        casacore::Array<casacore::Double> result; // ImageStatistics result

        for (size_t i = 0; i < requested_stats.size(); ++i) {
            // get requested statistics values
            auto carta_stats_type = requested_stats[i];

            // Clear previous results
            dbl_result.clear();

            switch (carta_stats_type) {
                case CARTA::StatsType::NumPixels: {
                    num_points.tovector(dbl_result); // Already retrieved before loop
                    break;
                }
                case CARTA::StatsType::Blc:
                case CARTA::StatsType::Trc:
                case CARTA::StatsType::MinPos:
                case CARTA::StatsType::MaxPos: {
                    GetPositionStats(image, image_stats, carta_stats_type, dbl_result);
                    break;
                }
                case CARTA::StatsType::FluxDensity: {
                    ComputeFluxDensity(image, image_stats, dbl_result);
                    break;
                }
                default: {
                    try {
                        casacore::LatticeStatsBase::StatisticsTypes lattice_stats_type = carta_stats_to_casacore.at(carta_stats_type);
                        result.resize();

                        if (image_stats.getStatistic(result, lattice_stats_type)) {
                            // return result Array for stats type
                            if (anyEQ(result, 0.0)) {
                                // Convert any 0 result to NaN if number of points is zero
                                for (size_t j = 0; j < result.size(); ++j) {
                                    casacore::IPosition index(1, j);
                                    if ((result(index) == 0.0) && (num_points(index) == 0.0)) {
                                        result(index) = DOUBLE_NAN;
                                    }
                                }
                            }

                            if (carta_stats_type == CARTA::StatsType::Extrema) {
                                // Result is MIN
                                std::vector<double> min_result;
                                result.tovector(min_result);
                                // Get MAX
                                if (image_stats.getStatistic(result, casacore::LatticeStatsBase::MAX)) {
                                    std::vector<double> max_result;
                                    result.tovector(max_result);
                                    // Result is greater of abs(MIN) and abs(MAX), inserted in dbl_result
                                    std::transform(min_result.begin(), min_result.end(), max_result.begin(), std::back_inserter(dbl_result),
                                        [](double min, double max) { return (abs(min) > abs(max) ? min : max); });
                                }
                            } else {
                                result.tovector(dbl_result);
                            }
                        }
                    } catch (const casacore::AipsError& err) {
                        // Leave dbl_result empty, to be filled with nan.
                    } catch (const std::out_of_range& err) {
                        // Should not happen, all remaining stats types covered in map.
                    }
                    break;
                }
            }

            if (dbl_result.empty()) {
                // Stat failed: set to NaN
                for (size_t j = 0; j < result_size; ++j) {
                    dbl_result.push_back(DOUBLE_NAN);
                }
            }
            stats_values.emplace(carta_stats_type, dbl_result);
        }
    }

    return true;
}

} // namespace

bool CalcStatsValues(std::map<CARTA::StatsType, std::vector<double>>& stats_values, const std::vector<CARTA::StatsType>& requested_stats,
    const casacore::ImageInterface<float>& image, bool per_channel) {
    // A pixel read can fail, for example on a corrupt chunk of a Zarr image. casacore then throws.
    // The statistics often run on a worker thread, where an exception would end the backend.
    try {
        return CalcStatsValuesOrThrow(stats_values, requested_stats, image, per_channel);
    } catch (const std::bad_alloc&) {
        spdlog::error("Statistics failed: out of memory");
    } catch (const casacore::AipsError& error) {
        spdlog::error("Statistics failed: {}", error.getMesg());
    } catch (const std::exception& error) {
        spdlog::error("Statistics failed: {}", error.what());
    }
    stats_values.clear();
    return false;
}

void GetPositionStats(const casacore::ImageInterface<float>& image, casacore::ImageStatistics<float> image_stats,
    CARTA::StatsType carta_stats_type, std::vector<double>& result) {
    // Calculate position-related stats and return in dbl_result
    std::vector<int> int_result;

    switch (carta_stats_type) {
        case CARTA::StatsType::Blc: {
            const casacore::IPosition blc(image.region().slicer().start());
            int_result = blc.asStdVector();
            break;
        }
        case CARTA::StatsType::Trc: {
            const casacore::IPosition trc(image.region().slicer().end());
            int_result = trc.asStdVector();
            break;
        }
        case CARTA::StatsType::MinPos:
        case CARTA::StatsType::MaxPos: {
            const casacore::IPosition blc(image.region().slicer().start());
            casacore::IPosition min_pos, max_pos;
            image_stats.getMinMaxPos(min_pos, max_pos);

            if (carta_stats_type == CARTA::StatsType::MinPos) {
                int_result = (blc + min_pos).asStdVector();
            } else { // MaxPos
                int_result = (blc + max_pos).asStdVector();
            }
            break;
        }
        default:
            break;
    }

    if (!int_result.empty()) {
        // Convert to double
        result.reserve(int_result.size());
        for (unsigned int j = 0; j < int_result.size(); ++j) {
            result.push_back(static_cast<double>(int_result[j]));
        }
    }
}

bool ComputeFluxDensity(
    const casacore::ImageInterface<float>& image, casacore::ImageStatistics<float> image_stats, std::vector<double>& result) {
    // Compute flux density when image has compatible units.  Value returned in flux_density.
    // Returns whether calculation succeeded.
    // Return if no image unit.
    casacore::String bunit(image.units().getName());
    if (bunit.empty()) {
        return false;
    }

    casacore::Array<casacore::Double> stats_result;
    if (!image_stats.getStatistic(stats_result, casacore::LatticeStatsBase::NPTS)) {
        return false;
    }
    auto npts = stats_result.tovector();
    stats_result.resize();
    if (!image_stats.getStatistic(stats_result, casacore::LatticeStatsBase::SUM)) {
        return false;
    }
    auto sums = stats_result.tovector();
    return ComputeFluxDensityFromSum(image, npts, sums, result);
}

bool ComputeFluxDensityFromSum(const casacore::ImageInterface<float>& image, const std::vector<double>& npts,
    const std::vector<double>& sums, std::vector<double>& result, int stokes) {
    casacore::String bunit(image.units().getName());
    if (bunit.empty() || npts.size() != sums.size()) {
        return false;
    }

    // Separate unit parts
    casacore::String flux_unit(bunit);
    casacore::String per_unit;
    if (bunit.contains("/")) {
        flux_unit = bunit.before("/");
        per_unit = bunit.after("/");
    }

    if (!flux_unit.contains("Jy") && !flux_unit.contains("K")) {
        spdlog::warn("Cannot compute flux density for image unit not in Jy or K.");
        return false;
    }

    // Casacore supports "unit-1" and "/unit" syntax so check for both.
    // A Jy unit with no "/" is per pixel only when it has no "unit-1" part, unlike "Jy.beam-1".
    bool has_inverse_unit = flux_unit.contains("beam-1") || flux_unit.contains("sr-1") || flux_unit.contains("arcsec-2");
    bool plain_jy = flux_unit.contains("Jy") && per_unit.empty() && !has_inverse_unit;
    bool per_pixel = flux_unit.contains("pixel-1") || (per_unit == "pixel") || plain_jy;

    // Get area for one pixel
    casacore::Quantity area_unit, pixel_area;
    if (!per_pixel) {
        auto increments = image.coordinates().increment();
        auto units = image.coordinates().worldAxisUnits();
        area_unit = casacore::Quantity(1.0, units[0]) * casacore::Quantity(1.0, units[1]);
        pixel_area = casacore::Quantity(std::fabs(increments[0] * increments[1]), area_unit.getUnit());
    }

    for (size_t i = 0; i < npts.size(); ++i) {
        if (npts[i] == 0) {
            result.push_back(DOUBLE_NAN);
        } else {
            double sum = sums[i];

            try {
                if (per_pixel) {
                    result.push_back(sum);
                } else {
                    // Convert pixel area to per_unit
                    if (flux_unit.contains("beam-1") || per_unit.contains("beam")) {
                        double pixel_area_sr = pixel_area.get("sr").getValue();
                        double beam_area_sr;
                        if (!GetBeamArea(image, i, "sr", beam_area_sr, stokes)) {
                            return false;
                        }
                        result.push_back(sum * pixel_area_sr / beam_area_sr);
                    } else if (flux_unit.contains("sr-1") || per_unit == "sr") {
                        double pixel_area_sr = pixel_area.get("sr").getValue();
                        result.push_back(sum * pixel_area_sr);
                    } else if (flux_unit.contains("arcsec-2") || per_unit == "arcsec2" || (flux_unit == "K" && per_unit.empty())) {
                        double pixel_area_arcsec2 = pixel_area.get("arcsec2").getValue();
                        result.push_back(sum * pixel_area_arcsec2);
                    }
                }
            } catch (const casacore::AipsError& err) {
                return false;
            }
        }
    }

    return true;
}

bool GetBeamArea(const casacore::ImageInterface<float>& image, int channel, const casacore::String unit, double& beam_area, int stokes) {
    // Return beam area in solid angle unit `unit` in `angle` for requested channel.
    // Returns false if image has no restoring beam  or unit is not a solid angle unit.
    if (!image.imageInfo().hasBeam()) {
        spdlog::warn("Image has no beam for flux density");
        return false;
    }

    beam_area = image.imageInfo().restoringBeam(channel, stokes).getArea(unit);
    return true;
}

} // namespace carta
