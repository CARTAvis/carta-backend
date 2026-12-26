/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

// # StatsCalculator.cc: functions for calculating statistics and histograms

#include "StatsCalculator.h"

#include <algorithm>
#include <exception>
#include <limits>
#include <memory>

#include <casacore/casa/Arrays/ArrayMath.h>
#include <casacore/images/Images/SubImage.h>
#include <casacore/lattices/LatticeMath/LatticeStatsDataProvider.h>
#include <casacore/lattices/LatticeMath/MaskedLatticeStatsDataProvider.h>
#include <casacore/lattices/Lattices/LatticeStepper.h>
#include <casacore/lattices/Lattices/SubLattice.h>
#include <casacore/scimath/StatsFramework/ClassicalStatistics.h>

#include "Logger/Logger.h"
#include "Util/Nan.h"

namespace carta {

// Above this size, ClassicalStatistics finds quantiles by binning instead of sorting the values, so that it
// does not copy a large region. This is the casacore default.
static constexpr casacore::uInt QUANTILE_ARRAY_BYTES = 4096 * 4096;

// Not an AipsError, so that the handlers for failed statistics do not catch it.
class StatsCancelled : public std::exception {};

// Stops a calculation in casacore, which has no way to interrupt it: casacore reads the image in chunks, and each read checks
// first whether to throw StatsCancelled.
class CancellableImage : public casacore::SubImage<float> {
public:
    CancellableImage(const casacore::ImageInterface<float>& image, const std::function<bool()>& is_cancelled)
        : casacore::SubImage<float>(image), _is_cancelled(is_cancelled) {}

    // The iterators of casacore read a clone.
    casacore::ImageInterface<float>* cloneII() const override {
        return new CancellableImage(*this);
    }

protected:
    casacore::Bool doGetSlice(casacore::Array<float>& buffer, const casacore::Slicer& section) override {
        if (_is_cancelled && _is_cancelled()) {
            throw StatsCancelled();
        }
        return casacore::SubImage<float>::doGetSlice(buffer, section);
    }
    casacore::LatticeIterInterface<float>* makeIter(const casacore::LatticeNavigator& navigator, casacore::Bool use_ref) const override {
        // That of SubImage iterates over the image inside, without the check.
        return casacore::Lattice<float>::makeIter(navigator, use_ref);
    }

private:
    std::function<bool()> _is_cancelled;
};

// Part of an image with the same check as CancellableImage. Creating one for each plane costs less than a SubLattice of a
// CancellableImage, which copies the image and its coordinates.
class CancellableLattice : public casacore::SubLattice<float> {
public:
    CancellableLattice(
        const casacore::MaskedLattice<float>& lattice, const casacore::Slicer& slicer, const std::function<bool()>& is_cancelled)
        : casacore::SubLattice<float>(lattice, slicer), _is_cancelled(is_cancelled) {}

    // The iterators of casacore read a clone.
    casacore::MaskedLattice<float>* cloneML() const override {
        return new CancellableLattice(*this);
    }

protected:
    casacore::Bool doGetSlice(casacore::Array<float>& buffer, const casacore::Slicer& section) override {
        if (_is_cancelled && _is_cancelled()) {
            throw StatsCancelled();
        }
        return casacore::SubLattice<float>::doGetSlice(buffer, section);
    }

private:
    std::function<bool()> _is_cancelled;
};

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

static bool CalcImageStats(std::map<CARTA::StatsType, std::vector<double>>& stats_values,
    const std::vector<CARTA::StatsType>& requested_stats, const casacore::ImageInterface<float>& image, bool per_channel,
    const std::function<bool()>& is_cancelled) {
    // casacore::ImageStatistics reads the pixels through this image; use the original image for its region and metadata.
    const CancellableImage cancellable_image(image, is_cancelled);

    // Use ImageStatistics to fill statistics values according to type;
    // template type matches image type
    casacore::ImageStatistics<float> image_stats(cancellable_image, /*showProgress*/ false, /*forceDisk*/ false, /*clone*/ false);
    // Computed images have NaN pixels without a mask, so count only finite values.
    const casacore::Vector<float> finite_values(
        std::vector<float>{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::max()});
    image_stats.setInExCludeRange(finite_values, casacore::Vector<float>());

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

    const bool needs_num_points = std::any_of(requested_stats.begin(), requested_stats.end(), [](CARTA::StatsType type) {
        switch (type) {
            case CARTA::StatsType::Median:
            case CARTA::StatsType::MedAbsDevMed:
            case CARTA::StatsType::Quartile:
            case CARTA::StatsType::Q1:
            case CARTA::StatsType::Q3:
            case CARTA::StatsType::Blc:
            case CARTA::StatsType::Trc:
            case CARTA::StatsType::MinPos:
            case CARTA::StatsType::MaxPos:
            case CARTA::StatsType::Blcf:
            case CARTA::StatsType::Trcf:
            case CARTA::StatsType::MinPosf:
            case CARTA::StatsType::MaxPosf:
                return false;
            default:
                return true;
        }
    });

    // num_points is used for pixel counts and to map empty basic-stat results to NaN.
    casacore::Array<casacore::Double> num_points;
    if (needs_num_points) {
        image_stats.getStatistic(num_points, casacore::LatticeStatsBase::NPTS);
        if (num_points.empty() && !image.shape().empty()) {
            // casacore has no results at all without valid pixels, but computed polarizations need the NaN values
            num_points.resize(casacore::IPosition(1, result_size));
            num_points = 0.0;
        }
    }

    if (!image.shape().empty()) {
        std::vector<double> dbl_result;           // return value in stats_value map
        casacore::Array<casacore::Double> result; // ImageStatistics result

        const std::vector<CARTA::StatsType> quantile_stats = {
            CARTA::StatsType::Median, CARTA::StatsType::Q1, CARTA::StatsType::Q3, CARTA::StatsType::Quartile};
        const bool calculate_quantiles =
            std::any_of(quantile_stats.begin(), quantile_stats.end(), [&requested_stats](CARTA::StatsType type) {
                return std::find(requested_stats.begin(), requested_stats.end(), type) != requested_stats.end();
            });
        const bool calculate_mad =
            std::find(requested_stats.begin(), requested_stats.end(), CARTA::StatsType::MedAbsDevMed) != requested_stats.end();
        if (calculate_quantiles || calculate_mad) {
            // ImageStatistics always computes MAD along with quantiles. Use the lower-level API
            // so that the extra deviation sort only runs when MAD is requested.
            // As in ImageStatistics, a data provider reads each plane in chunks: the quantiles
            // need several passes over the data, and holding a large region in memory for them
            // would need several times its size.
            const auto image_shape = image.shape();
            auto cursor_shape = image_shape;
            if (per_channel) {
                for (size_t axis = 2; axis < cursor_shape.size(); ++axis) {
                    cursor_shape[axis] = 1;
                }
            }
            // Count only finite values, as the basic statistics do.
            const std::vector<std::pair<double, double>> finite_range = {
                {-std::numeric_limits<float>::max(), std::numeric_limits<float>::max()}};
            casacore::LatticeStepper stepper(image_shape, cursor_shape);
            for (stepper.reset(); !stepper.atEnd(); stepper++) {
                CancellableLattice plane(
                    image, casacore::Slicer(stepper.position(), stepper.endPosition(), casacore::Slicer::endIsLast), is_cancelled);
                casacore::LatticeStatsDataProvider<float> lattice_provider;
                casacore::MaskedLatticeStatsDataProvider<float> masked_provider;
                casacore::LatticeStatsDataProviderBase<float>* provider;
                if (plane.isMasked()) {
                    masked_provider.setLattice(plane);
                    provider = &masked_provider;
                } else {
                    lattice_provider.setLattice(plane);
                    provider = &lattice_provider;
                }
                provider->setRanges(finite_range, true);
                casacore::ClassicalStatistics<double, const float*, const bool*> statistics;
                statistics.setDataProvider(provider);
                double median = DOUBLE_NAN, q1 = DOUBLE_NAN, q3 = DOUBLE_NAN, mad = DOUBLE_NAN;
                try {
                    casacore::uInt64 npts(0);
                    double min(0), max(0);
                    statistics.getMinMaxNpts(npts, min, max);
                    if (npts > 0) {
                        auto known_npts = std::make_shared<casacore::uInt64>(npts);
                        auto known_min = std::make_shared<double>(min);
                        auto known_max = std::make_shared<double>(max);
                        // The bin counts of ImageStatistics, which keep the number of passes low for large regions.
                        const casacore::uInt n_bins = std::max<casacore::uInt64>(10000, npts / 1000);
                        if (calculate_quantiles) {
                            std::map<double, double> quantiles;
                            median = statistics.getMedianAndQuantiles(
                                quantiles, {0.25, 0.75}, known_npts, known_min, known_max, QUANTILE_ARRAY_BYTES, false, n_bins);
                            q1 = quantiles.at(0.25);
                            q3 = quantiles.at(0.75);
                        }
                        if (calculate_mad) {
                            mad = statistics.getMedianAbsDevMed(known_npts, known_min, known_max, QUANTILE_ARRAY_BYTES, false, n_bins);
                        }
                    }
                } catch (const casacore::AipsError& err) {
                    // As for the basic statistics, a failed calculation gives NaN instead of stopping the others.
                    spdlog::debug("Error calculating quantile statistics: {}", err.getMesg());
                    median = q1 = q3 = mad = DOUBLE_NAN;
                }
                if (calculate_quantiles) {
                    stats_values[CARTA::StatsType::Median].push_back(median);
                    stats_values[CARTA::StatsType::Q1].push_back(q1);
                    stats_values[CARTA::StatsType::Q3].push_back(q3);
                    stats_values[CARTA::StatsType::Quartile].push_back(q3 - q1);
                }
                if (calculate_mad) {
                    stats_values[CARTA::StatsType::MedAbsDevMed].push_back(mad);
                }
            }
        }

        for (size_t i = 0; i < requested_stats.size(); ++i) {
            // get requested statistics values
            auto carta_stats_type = requested_stats[i];
            if (stats_values.count(carta_stats_type)) {
                continue;
            }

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
                    if (dbl_result.size() != result_size) {
                        dbl_result.clear(); // only blank channels have a value if the unit has no conversion or the beam is missing
                    }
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

bool CalcStatsValues(std::map<CARTA::StatsType, std::vector<double>>& stats_values, const std::vector<CARTA::StatsType>& requested_stats,
    const casacore::ImageInterface<float>& image, bool per_channel, const std::function<bool()>& is_cancelled) {
    try {
        return CalcImageStats(stats_values, requested_stats, image, per_channel, is_cancelled);
    } catch (const StatsCancelled&) {
        spdlog::debug("Statistics calculation cancelled.");
        stats_values.clear();
        return false;
    }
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
            if (min_pos.empty() || max_pos.empty()) {
                break; // no valid pixels
            }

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
    const std::vector<double>& sums, std::vector<double>& result) {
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
        // Quantity::get does not throw for other units, such as the frequency of a PV image
        if (!casacore::Quantity(1.0, units[0]).isConform("rad") || !casacore::Quantity(1.0, units[1]).isConform("rad")) {
            spdlog::warn("Cannot compute flux density for image axes that are not angles.");
            return false;
        }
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
                        if (!GetBeamArea(image, i, "sr", beam_area_sr)) {
                            return false;
                        }
                        result.push_back(sum * pixel_area_sr / beam_area_sr);
                    } else if (flux_unit.contains("sr-1") || per_unit == "sr") {
                        double pixel_area_sr = pixel_area.get("sr").getValue();
                        result.push_back(sum * pixel_area_sr);
                    } else if (flux_unit.contains("arcsec-2") || per_unit == "arcsec2" ||
                               (per_unit.empty() && (flux_unit == "K" || flux_unit == "mK" || flux_unit == "uK"))) {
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

bool GetBeamArea(const casacore::ImageInterface<float>& image, int channel, const casacore::String unit, double& beam_area) {
    // Return beam area in solid angle unit `unit` in `angle` for requested channel.
    // Returns false if image has no restoring beam  or unit is not a solid angle unit.
    if (!image.imageInfo().hasBeam()) {
        spdlog::warn("Image has no beam for flux density");
        return false;
    }

    beam_area = image.imageInfo().restoringBeam(channel).getArea(unit);
    return true;
}

} // namespace carta
