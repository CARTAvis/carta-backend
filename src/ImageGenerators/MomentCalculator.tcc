/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEGENERATORS_MOMENTCALCULATOR_TCC_
#define CARTA_SRC_IMAGEGENERATORS_MOMENTCALCULATOR_TCC_

#include <algorithm>
#include <cmath>

#include <casacore/casa/Arrays/ArrayMath.h>
#include <casacore/casa/Exceptions/Error.h>
#include <casacore/casa/Quanta/Quantum.h>
#include <casacore/casa/Utilities/Assert.h>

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
      _world(csys.nWorldAxes()),
      _axis_pixel(1),
      _axis_world(1) {
    _range[0] = range.size() > 0 ? range[0] : T(0);
    _range[1] = range.size() > 1 ? range[1] : T(0);

    _weighted_coordinates = Requested(IM::WEIGHTED_MEAN_COORDINATE) || Requested(IM::WEIGHTED_DISPERSION_COORDINATE);
    _median = Requested(IM::MEDIAN);
    _median_coordinate = Requested(IM::MEDIAN_COORDINATE);
    _maximum_coordinate = Requested(IM::MAXIMUM_COORDINATE);
    _minimum_coordinate = Requested(IM::MINIMUM_COORDINATE);
    _abs_deviation = Requested(IM::ABS_MEAN_DEVIATION);
    _keep_values = _median || _median_coordinate || _abs_deviation;

    casacore::Int axis_in_coordinate;
    _csys.findPixelAxis(_moment_coordinate_index, axis_in_coordinate, _moment_axis);
    const auto& moment_coordinate = _csys.coordinate(_moment_coordinate_index);
    _separable = (moment_coordinate.nPixelAxes() == 1) && (moment_coordinate.nWorldAxes() == 1);

    if (_convert_to_velocity) {
        _image_spectral = _csys.spectralCoordinate(_moment_coordinate_index);
        _velocity_coordinate = _image_spectral;
        // casa keeps the image's velocity unit here, so an image in m/s gave coordinates 1000 times too large in km/s
        _image_spectral.setVelocity("km/s", _image_spectral.velocityDoppler());
        _velocity_coordinate.setVelocity("km/s", velocity_type);
        // Width of the reference channel in velocity
        casacore::Quantum<casacore::Double> velocity0, velocity1;
        double reference_pixel = _velocity_coordinate.referencePixel()[0];
        _velocity_coordinate.pixelToVelocity(velocity0, reference_pixel - 0.5);
        _velocity_coordinate.pixelToVelocity(velocity1, reference_pixel + 0.5);
        _channel_width = std::abs(velocity1.getValue() - velocity0.getValue());
    } else {
        _channel_width = std::abs(_csys.increment()[_world_moment_axis]);
    }

    if (_separable && _weighted_coordinates) {
        _channel_coordinates.resize(image_shape[_moment_axis]);
        for (size_t i = 0; i < _channel_coordinates.size(); ++i) {
            _channel_coordinates[i] = Coordinate(i, true);
        }
    }
}

template <class T>
bool MomentCalculator<T>::Requested(int moment) const {
    return std::find(_moments.begin(), _moments.end(), moment) != _moments.end();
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
double MomentCalculator<T>::Coordinate(double pixel, bool weighted) {
    double coordinate;
    if (_separable) {
        // Only the coordinate of the moment axis, not the others such as the direction coordinate
        _axis_pixel[0] = pixel;
        _csys.coordinate(_moment_coordinate_index).toWorld(_axis_world, _axis_pixel);
        coordinate = _axis_world[0];
    } else {
        _pixel[_moment_axis] = pixel;
        _csys.toWorld(_world, _pixel);
        coordinate = _world[_world_moment_axis];
    }
    if (_convert_to_velocity) {
        // Not the frequencyToVelocity overload for a double, which uses a static variable
        casacore::Quantum<casacore::Double> velocity;
        (weighted ? _velocity_coordinate : _image_spectral).frequencyToVelocity(velocity, coordinate);
        return velocity.getValue();
    }
    return coordinate;
}

template <class T>
void MomentCalculator<T>::multiProcess(casacore::Vector<T>& moments, casacore::Vector<casacore::Bool>& moments_mask,
    const casacore::Vector<T>& profile, const casacore::Vector<casacore::Bool>& profile_mask, const casacore::IPosition& position) {
    // Contiguous copies of strided profiles, as casa reads them, freed on return or on an exception
    Storage<T> value_storage(profile);
    const T* values = value_storage.data();
    std::optional<Storage<casacore::Bool>> mask_storage;
    if (!profile_mask.empty()) {
        mask_storage.emplace(profile_mask);
    }
    const casacore::Bool* mask = mask_storage ? mask_storage->data() : nullptr;

    // The range selects pixels by the values of the selection lattice if there is one
    casacore::Array<T> selection;
    std::optional<Storage<T>> selection_storage;
    const T* select = values;
    if (_selection_lattice && (_do_include || _do_exclude)) {
        casacore::IPosition slice_shape(position.size(), 1);
        slice_shape[_moment_axis] = profile.size();
        _selection_lattice->getSlice(selection, position, slice_shape, true);
        selection_storage.emplace(selection);
        select = selection_storage->data();
    }

    if (!_separable) {
        // The coordinate depends on the position of the profile
        for (size_t i = 0; i < position.size(); ++i) {
            _pixel[i] = position[i];
        }
    }

    // Select the channels and add up the sums in double precision in one pass, as casa does. Keep the selected values only for
    // the moments that need a second pass.
    _values.clear();
    _channels.clear();
    size_t n_points(0), n_nonzero(0);
    double sum(0), sum_sq(0);
    // Sums of the coordinate offsets from the first nonzero value, so that they do not lose precision to a large coordinate or to
    // zeros far from the line
    double first_coordinate(0), sum_offset(0), sum_offset_sq(0);
    bool has_first_coordinate(false);
    auto selected = [&](casacore::uInt i) {
        if (mask && !mask[i]) {
            return false;
        }
        if (_do_include && !((select[i] >= _range[0]) && (select[i] <= _range[1]))) {
            return false;
        }
        if (_do_exclude && !((select[i] <= _range[0]) || (select[i] >= _range[1]))) {
            return false;
        }
        return true;
    };
    // The minimum and maximum start at the first selected value. A check for the first value inside the loop made it 1.5 times slower.
    casacore::uInt first = 0;
    while ((first < profile.size()) && !selected(first)) {
        ++first;
    }
    T min_value = (first < profile.size()) ? values[first] : T(0);
    T max_value = min_value;
    casacore::uInt min_channel(first), max_channel(first);
    for (casacore::uInt i = first; i < profile.size(); ++i) {
        if (!selected(i)) {
            continue;
        }
        T datum = values[i];
        double value = datum;
        ++n_points;
        sum += value;
        sum_sq += value * value;
        n_nonzero += (value != 0);
        if (datum < min_value) {
            min_value = datum;
            min_channel = i;
        }
        if (datum > max_value) {
            max_value = datum;
            max_channel = i;
        }
        if (_weighted_coordinates && (value != 0)) {
            double coordinate = _separable ? _channel_coordinates[i] : Coordinate(i, true);
            if (!has_first_coordinate) {
                first_coordinate = coordinate;
                has_first_coordinate = true;
            }
            double offset = coordinate - first_coordinate;
            sum_offset += value * offset;
            sum_offset_sq += value * offset * offset;
        }
        if (_keep_values) {
            _values.push_back(datum);
            _channels.push_back(i);
        }
    }

    if (n_points == 0) {
        moments = T(0);
        moments_mask = false;
        return;
    }

    _results.fill(T(0));
    _results_mask.fill(true);

    _results[IM::AVERAGE] = sum / n_points;
    _results[IM::INTEGRATED] = sum * _channel_width;

    if (_weighted_coordinates && (std::abs(sum) > 0)) {
        double mean_offset = sum_offset / sum;
        _results[IM::WEIGHTED_MEAN_COORDINATE] = first_coordinate + mean_offset;
        // With one channel of nonzero value the variance is 0, but rounding can leave a tiny positive value
        double variance = (n_nonzero > 1) ? std::abs(sum_offset_sq / sum - mean_offset * mean_offset) : 0;
        if (variance > 0) {
            _results[IM::WEIGHTED_DISPERSION_COORDINATE] = std::sqrt(variance);
        } else {
            _results_mask[IM::WEIGHTED_DISPERSION_COORDINATE] = false;
        }
    } else {
        _results_mask[IM::WEIGHTED_MEAN_COORDINATE] = false;
        _results_mask[IM::WEIGHTED_DISPERSION_COORDINATE] = false;
    }

    double variance = (n_points > 1) ? (sum_sq - sum * sum / n_points) / (n_points - 1) : 0;
    if ((n_points > 1) && (casacore::Float(variance) > 0)) {
        _results[IM::STANDARD_DEVIATION] = std::sqrt(variance);
    } else {
        _results_mask[IM::STANDARD_DEVIATION] = false;
    }

    _results[IM::RMS] = std::sqrt(sum_sq / n_points);

    if (_abs_deviation) {
        T mean_value = sum / n_points;
        double sum_abs_dev(0);
        for (size_t k = 0; k < n_points; ++k) {
            sum_abs_dev += std::abs(_values[k] - mean_value);
        }
        _results[IM::ABS_MEAN_DEVIATION] = sum_abs_dev / n_points;
    }

    _results[IM::MAXIMUM] = max_value;
    _results[IM::MINIMUM] = min_value;
    if (_maximum_coordinate) {
        _results[IM::MAXIMUM_COORDINATE] = Coordinate(max_channel, false);
    }
    if (_minimum_coordinate) {
        _results[IM::MINIMUM_COORDINATE] = Coordinate(min_channel, false);
    }

    if (_median_coordinate) {
        // Where the running sum of |value| reaches half of the total. Each channel adds its |value| evenly across its width, from its
        // lower edge (pixel - 0.5) to its upper edge (pixel + 0.5), and a channel that is not selected adds nothing.
        double total(0);
        for (const auto& value : _values) {
            total += std::abs(value);
        }
        double half(total / 2), running(0);
        double median_pixel(_channels[0]);
        for (size_t k = 0; k < n_points; ++k) {
            double weight = std::abs(_values[k]);
            if (running + weight >= half) {
                // Rounding can put half - running a little above weight
                median_pixel = (weight > 0) ? _channels[k] - 0.5 + std::min(1.0, (half - running) / weight) : _channels[k];
                break;
            }
            running += weight;
        }
        _results[IM::MEDIAN_COORDINATE] = Coordinate(median_pixel, false);
    }

    if (_median) {
        // Last, as it reorders the values
        casacore::Vector<T> values(casacore::IPosition(1, n_points), _values.data(), casacore::SHARE);
        _results[IM::MEDIAN] = casacore::median(values, false, (n_points <= 100), true);
    }

    for (size_t i = 0; i < _moments.size(); ++i) {
        moments[i] = _results[_moments[i]];
        moments_mask[i] = _results_mask[_moments[i]];
    }
}

} // namespace carta

#endif // CARTA_SRC_IMAGEGENERATORS_MOMENTCALCULATOR_TCC_
