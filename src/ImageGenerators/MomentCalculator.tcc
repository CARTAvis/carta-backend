/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEGENERATORS_MOMENTCALCULATOR_TCC_
#define CARTA_SRC_IMAGEGENERATORS_MOMENTCALCULATOR_TCC_

#include <cmath>

#include <casacore/casa/Arrays/ArrayMath.h>
#include <casacore/casa/Exceptions/Error.h>
#include <casacore/casa/Quanta/Quantum.h>
#include <imageanalysis/ImageAnalysis/MomentsBase.h>

namespace carta {

template <class T>
MomentCalculator<T>::MomentCalculator(const casacore::Vector<casacore::Int>& moments, const casacore::CoordinateSystem& csys,
    casacore::uInt moment_axis, const casacore::IPosition& image_shape, bool convert_to_velocity, casacore::MDoppler::Types velocity_type,
    const casacore::Vector<T>& range, bool do_include, bool do_exclude, std::shared_ptr<casacore::Lattice<T>> selection_lattice)
    : _moments(moments.copy()),
      _csys(csys),
      _moment_axis(moment_axis),
      _world_moment_axis(csys.pixelAxisToWorldAxis(moment_axis)),
      _convert_to_velocity(convert_to_velocity),
      _channel_width(1.0),
      _do_include(do_include),
      _do_exclude(do_exclude),
      _selection_lattice(selection_lattice),
      _pixel(csys.referencePixel()),
      _world(csys.nWorldAxes()) {
    _range[0] = range.size() > 0 ? range[0] : T(0);
    _range[1] = range.size() > 1 ? range[1] : T(0);

    casacore::Int coordinate, axis_in_coordinate;
    _csys.findPixelAxis(coordinate, axis_in_coordinate, _moment_axis);
    const auto& moment_coordinate = _csys.coordinate(coordinate);
    _separable = (moment_coordinate.nPixelAxes() == 1) && (moment_coordinate.nWorldAxes() == 1);

    if (_convert_to_velocity) {
        _velocity_coordinate = _csys.spectralCoordinate(coordinate);
        _velocity_coordinate.setVelocity("km/s", velocity_type);
        // Width of the reference channel in velocity
        casacore::Quantum<casacore::Double> velocity0, velocity1;
        double reference_pixel = _velocity_coordinate.referencePixel()[0];
        _velocity_coordinate.pixelToVelocity(velocity0, reference_pixel - 0.5);
        _velocity_coordinate.pixelToVelocity(velocity1, reference_pixel + 0.5);
        _channel_width = std::abs(velocity1.getValue() - velocity0.getValue());
    } else {
        _channel_width = std::abs(moment_coordinate.increment()[axis_in_coordinate]);
    }

    if (_separable) {
        casacore::IPosition position(image_shape.size(), 0);
        _channel_coordinates.resize(image_shape[_moment_axis]);
        for (size_t i = 0; i < _channel_coordinates.size(); ++i) {
            _channel_coordinates[i] = Coordinate(i, position);
        }
    }
}

template <class T>
void MomentCalculator<T>::init(casacore::uInt n_out_pixels_per_collapse) {
    AlwaysAssert(n_out_pixels_per_collapse == 1, casacore::AipsError);
}

template <class T>
void MomentCalculator<T>::process(
    T&, casacore::Bool&, const casacore::Vector<T>&, const casacore::Vector<casacore::Bool>&, const casacore::IPosition&) {
    throw casacore::AipsError("MomentCalculator::process is not implemented, use multiProcess");
}

template <class T>
double MomentCalculator<T>::Coordinate(double pixel, const casacore::IPosition& position) {
    if (!_separable) {
        for (size_t i = 0; i < position.size(); ++i) {
            _pixel[i] = position[i];
        }
    }
    _pixel[_moment_axis] = pixel;
    _csys.toWorld(_world, _pixel);
    double coordinate = _world[_world_moment_axis];
    if (_convert_to_velocity) {
        double velocity;
        _velocity_coordinate.frequencyToVelocity(velocity, coordinate);
        return velocity;
    }
    return coordinate;
}

template <class T>
void MomentCalculator<T>::multiProcess(casacore::Vector<T>& moments, casacore::Vector<casacore::Bool>& moments_mask,
    const casacore::Vector<T>& profile, const casacore::Vector<casacore::Bool>& profile_mask, const casacore::IPosition& position) {
    using IM = casa::MomentsBase<casacore::Float>;

    // The range selects pixels by the values of the selection lattice if there is one
    casacore::Vector<T> selection(profile);
    if (_selection_lattice && (_do_include || _do_exclude)) {
        casacore::IPosition slice_shape(position.size(), 1);
        slice_shape[_moment_axis] = profile.size();
        casacore::Array<T> slice;
        _selection_lattice->getSlice(slice, position, slice_shape, true);
        selection.reference(slice);
    }

    _values.clear();
    _channels.clear();
    for (casacore::uInt i = 0; i < profile.size(); ++i) {
        if (!profile_mask.empty() && !profile_mask[i]) {
            continue;
        }
        if (_do_include && !((selection[i] >= _range[0]) && (selection[i] <= _range[1]))) {
            continue;
        }
        if (_do_exclude && !((selection[i] <= _range[0]) || (selection[i] >= _range[1]))) {
            continue;
        }
        _values.push_back(profile[i]);
        _channels.push_back(i);
    }

    size_t n_points = _values.size();
    if (n_points == 0) {
        moments = T(0);
        moments_mask = false;
        return;
    }

    _coordinates.resize(n_points);
    for (size_t k = 0; k < n_points; ++k) {
        _coordinates[k] = _separable ? _channel_coordinates[_channels[k]] : Coordinate(_channels[k], position);
    }

    // Sums in double precision
    double sum(0), sum_sq(0), sum_coord(0);
    T min_value(1.0e30), max_value(-1.0e30);
    casacore::Int min_channel(-1), max_channel(-1);
    for (size_t k = 0; k < n_points; ++k) {
        double value = _values[k];
        sum += value;
        sum_sq += value * value;
        sum_coord += value * _coordinates[k];
        if (_values[k] < min_value) {
            min_value = _values[k];
            min_channel = _channels[k];
        }
        if (_values[k] > max_value) {
            max_value = _values[k];
            max_channel = _channels[k];
        }
    }

    casacore::Vector<T> results(IM::NMOMENTS, T(0));
    casacore::Vector<casacore::Bool> results_mask(IM::NMOMENTS, true);

    results[IM::AVERAGE] = sum / n_points;
    results[IM::INTEGRATED] = sum * _channel_width;

    if (std::abs(sum) > 0) {
        double mean_coord = sum_coord / sum;
        results[IM::WEIGHTED_MEAN_COORDINATE] = mean_coord;
        // Variance about the mean coordinate, so that it does not lose precision to the square of a large coordinate
        double sum_dev_sq(0);
        for (size_t k = 0; k < n_points; ++k) {
            double deviation = _coordinates[k] - mean_coord;
            sum_dev_sq += _values[k] * deviation * deviation;
        }
        double variance = std::abs(sum_dev_sq / sum);
        if ((n_points > 1) && (variance > 0)) {
            results[IM::WEIGHTED_DISPERSION_COORDINATE] = std::sqrt(variance);
        } else {
            results_mask[IM::WEIGHTED_DISPERSION_COORDINATE] = false;
        }
    } else {
        results_mask[IM::WEIGHTED_MEAN_COORDINATE] = false;
        results_mask[IM::WEIGHTED_DISPERSION_COORDINATE] = false;
    }

    double variance = (n_points > 1) ? (sum_sq - sum * sum / n_points) / (n_points - 1) : 0;
    if ((n_points > 1) && (casacore::Float(variance) > 0)) {
        results[IM::STANDARD_DEVIATION] = std::sqrt(variance);
    } else {
        results_mask[IM::STANDARD_DEVIATION] = false;
    }

    results[IM::RMS] = std::sqrt(sum_sq / n_points);

    T mean_value = sum / n_points;
    double sum_abs_dev(0);
    for (size_t k = 0; k < n_points; ++k) {
        sum_abs_dev += std::abs(_values[k] - mean_value);
    }
    results[IM::ABS_MEAN_DEVIATION] = sum_abs_dev / n_points;

    results[IM::MAXIMUM] = max_value;
    results[IM::MINIMUM] = min_value;
    results[IM::MAXIMUM_COORDINATE] = Coordinate(max_channel, position);
    results[IM::MINIMUM_COORDINATE] = Coordinate(min_channel, position);

    casacore::Vector<T> values(casacore::IPosition(1, n_points), _values.data(), casacore::SHARE);
    results[IM::MEDIAN] = casacore::median(values);

    // Median coordinate: where the running sum of |value| reaches half of the total, interpolated between channels
    double total(0);
    for (const auto& value : _values) {
        total += std::abs(value);
    }
    double half(total / 2), running(0);
    double median_pixel(_channels[0]);
    for (size_t k = 0; k < n_points; ++k) {
        double next = running + std::abs(_values[k]);
        if (next >= half) {
            if (k > 0) {
                median_pixel = _channels[k - 1] + (half - running) / (next - running) * (double(_channels[k]) - _channels[k - 1]);
            }
            break;
        }
        running = next;
    }
    results[IM::MEDIAN_COORDINATE] = Coordinate(median_pixel, position);

    for (size_t i = 0; i < _moments.size(); ++i) {
        moments[i] = results[_moments[i]];
        moments_mask[i] = results_mask[_moments[i]];
    }
}

} // namespace carta

#endif // CARTA_SRC_IMAGEGENERATORS_MOMENTCALCULATOR_TCC_
