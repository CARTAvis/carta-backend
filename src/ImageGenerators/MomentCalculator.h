/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEGENERATORS_MOMENTCALCULATOR_H_
#define CARTA_SRC_IMAGEGENERATORS_MOMENTCALCULATOR_H_

#include <array>
#include <memory>
#include <optional>
#include <vector>

#include <casacore/coordinates/Coordinates/CoordinateSystem.h>
#include <casacore/coordinates/Coordinates/SpectralCoordinate.h>
#include <casacore/lattices/LatticeMath/LineCollapser.h>
#include <casacore/lattices/Lattices/Lattice.h>
#include <casacore/measures/Measures/MDoppler.h>
#include <imageanalysis/ImageAnalysis/MomentsBase.h>

namespace carta {

// Computes the moments of each profile along the moment axis, using only the pixels inside an include range or outside an exclude
// range. It replaces casa::MomentClip, which multiplies the integrated moment by the square of the channel width when the axis is
// not converted to velocity, loses the dispersion to float rounding, and does not interpolate the median coordinate.
template <class T>
class MomentCalculator : public casacore::LineCollapser<T, T> {
public:
    // moments: casa::MomentsBase moment types, in the order of the output lattices.
    // selection_lattice: if set, the include or exclude range applies to its values (such as a smoothed image) instead.
    MomentCalculator(const casacore::Vector<casacore::Int>& moments, const casacore::CoordinateSystem& csys, casacore::uInt moment_axis,
        const casacore::IPosition& image_shape, bool convert_to_velocity, casacore::MDoppler::Types velocity_type,
        const casacore::Vector<T>& range, bool do_include, bool do_exclude, std::shared_ptr<casacore::Lattice<T>> selection_lattice);

    void init(casacore::uInt n_out_pixels_per_collapse) override;
    casacore::Bool canHandleNullMask() const override {
        return true;
    }
    void process(T& result, casacore::Bool& result_mask, const casacore::Vector<T>& profile,
        const casacore::Vector<casacore::Bool>& profile_mask, const casacore::IPosition& position) override;
    void multiProcess(casacore::Vector<T>& moments, casacore::Vector<casacore::Bool>& moments_mask, const casacore::Vector<T>& profile,
        const casacore::Vector<casacore::Bool>& profile_mask, const casacore::IPosition& position) override;

private:
    using IM = casa::MomentsBase<T>;

    // Contiguous storage of an array, freed when it goes out of scope
    template <class V>
    class Storage {
    public:
        explicit Storage(const casacore::Array<V>& array) : _array(array), _data(array.getStorage(_delete)) {}
        Storage(const Storage&) = delete;
        Storage& operator=(const Storage&) = delete;
        ~Storage() {
            _array.freeStorage(_data, _delete);
        }
        const V* data() const {
            return _data;
        }

    private:
        const casacore::Array<V>& _array;
        bool _delete = false;
        const V* _data;
    };

    // Coordinate of a pixel on the moment axis, at the position set in _pixel. casa converts the weighted coordinates with the
    // requested velocity type, and the coordinates of the maximum, minimum and median with the image's own velocity type. Both
    // are in km/s.
    double Coordinate(double pixel, bool weighted);
    bool Requested(int moment) const;

    casacore::Vector<casacore::Int> _moments;
    casacore::CoordinateSystem _csys;
    casacore::uInt _moment_axis;
    casacore::Int _world_moment_axis;
    casacore::Int _moment_coordinate_index; // index in _csys of the coordinate of the moment axis
    bool _convert_to_velocity;
    casacore::SpectralCoordinate _velocity_coordinate; // in km/s with the requested velocity type
    casacore::SpectralCoordinate _image_spectral;      // in km/s with the image's own velocity type
    bool _separable;
    std::vector<double> _channel_coordinates; // of each channel, if the coordinate does not depend on the position
    double _channel_width;                    // in the unit of the moment axis, or in km/s if it is converted to velocity
    T _range[2];
    bool _do_include;
    bool _do_exclude;
    std::shared_ptr<casacore::Lattice<T>> _selection_lattice;

    // Which costly parts the requested moments need
    bool _weighted_coordinates;
    bool _median;
    bool _median_coordinate;
    bool _maximum_coordinate;
    bool _minimum_coordinate;
    bool _abs_deviation;
    bool _keep_values; // for the moments that need a second pass over the selected values

    // Buffers reused for each profile
    casacore::Vector<casacore::Double> _pixel;
    casacore::Vector<casacore::Double> _world;
    casacore::Vector<casacore::Double> _axis_pixel; // of the moment axis alone, if it is separable
    casacore::Vector<casacore::Double> _axis_world;
    std::vector<T> _values;
    std::vector<casacore::uInt> _channels;
    std::array<T, IM::NMOMENTS> _results;
    std::array<bool, IM::NMOMENTS> _results_mask;
};

} // namespace carta

#include "MomentCalculator.tcc"

#endif // CARTA_SRC_IMAGEGENERATORS_MOMENTCALCULATOR_H_
