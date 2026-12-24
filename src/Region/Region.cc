/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

// # Region.cc: implementation of class for managing a region

#include "Region.h"

#include <cmath>

#include <casacore/lattices/LRegions/LCExtension.h>
#include <casacore/lattices/LRegions/RegionType.h>

#include "RegionConverter.h"

using namespace carta;

Region::Region(const RegionState& state, std::shared_ptr<casacore::CoordinateSystem> csys)
    : _coord_sys(csys), _region_state(state), _valid(CheckRegionState(state)), _lcregion_set(false) {}

// *************************************************************************
// Region settings

bool Region::UpdateRegion(const RegionState& new_state, bool* region_changed, std::shared_ptr<casacore::CoordinateSystem> csys) {
    // Update region from region state
    bool valid = CheckRegionState(new_state);
    bool changed(false);

    if (valid) {
        // Discern changes, set new region state and reset the caches at once, so no thread gets the new state and then an old
        // LCRegion, and so two threads updating the region compare their new state with the state the other one set.
        std::scoped_lock lock(_region_state_mutex, _lcregion_mutex, _region_converter_mutex);
        bool ref_file_changed = (_region_state.reference_file_id != new_state.reference_file_id);
        if (ref_file_changed && !csys) {
            valid = false;
        } else {
            changed = (_region_state != new_state);
            _region_state = new_state;
            if (ref_file_changed) {
                _coord_sys = std::move(csys);
            }
            if (changed) {
                ResetRegionCache();
            }
        }
    }

    if (region_changed) {
        *region_changed = changed;
    }
    return valid;
}

void Region::ResetRegionCache() {
    _lcregion.reset();
    _lcregion_set = false;
    _lcregion_file_id = -1;
    ++_lcregion_version;
    _region_converter.reset();
}

std::shared_ptr<RegionConverter> Region::GetRegionConverter() {
    // Create converter if needed, and return a copy of the pointer so the caller can use it after the lock is released
    std::lock_guard<std::mutex> guard(_region_converter_mutex);
    if (!_region_converter) {
        RegionState region_state;
        std::shared_ptr<casacore::CoordinateSystem> coord_sys;
        {
            std::lock_guard<std::mutex> state_guard(_region_state_mutex);
            region_state = _region_state;
            coord_sys = _coord_sys;
        }
        _region_converter = std::make_shared<RegionConverter>(region_state, coord_sys);
    }
    return _region_converter;
}

// *************************************************************************
// Parameter checking

bool Region::CheckRegionState(const RegionState& state) {
    // Check the points, and that the rotation is finite: a NaN rotation gives a mask with no pixels
    return CheckPoints(state.control_points, state.type) && std::isfinite(state.rotation);
}

bool Region::CheckPoints(const std::vector<CARTA::Point>& points, CARTA::RegionType type) {
    // check number of points and that values are finite
    bool points_ok(false);
    size_t npoints(points.size());

    switch (type) {
        case CARTA::POINT:
        case CARTA::ANNPOINT: { // [(x,y)] single point
            points_ok = (npoints == 1) && PointsFinite(points);
            break;
        }
        case CARTA::LINE:
        case CARTA::ANNLINE:
        case CARTA::ANNVECTOR:
        case CARTA::ANNRULER: { // [(x1, y1), (x2, y2)] two points
            points_ok = (npoints == 2) && PointsFinite(points);
            break;
        }
        case CARTA::POLYLINE:
        case CARTA::POLYGON:
        case CARTA::ANNPOLYLINE:
        case CARTA::ANNPOLYGON: { // npoints > 2
            points_ok = (npoints > 2) && PointsFinite(points);
            break;
        }
        case CARTA::RECTANGLE:    // [(cx, cy), (width, height)]
        case CARTA::ANNRECTANGLE: // [(cx, cy), (width, height)]
        case CARTA::ELLIPSE:      // [(cx,cy), (bmaj, bmin)]
        case CARTA::ANNELLIPSE:   // [(cx,cy), (bmaj, bmin)]
        case CARTA::ANNCOMPASS: { // [(cx, cy), (length, length)]
            points_ok = (npoints == 2) && PointsFinite(points) && (points[1].x() > 0) && (points[1].y() > 0);
            break;
        }
        case CARTA::ANNTEXT: { // [(cx, cy), (width, height)]
            // width/height may be 0 on import, frontend will dynamically size textbox
            points_ok = (npoints == 2) && PointsFinite(points);
            break;
        }
        default:
            break;
    }

    return points_ok;
}

bool Region::PointsFinite(const std::vector<CARTA::Point>& points) {
    // check if NaN or inf points
    bool points_finite(true);
    for (auto& point : points) {
        if (!std::isfinite(point.x()) || !std::isfinite(point.y())) {
            points_finite = false;
            break;
        }
    }
    return points_finite;
}

// *************************************************************************
// Region connection state (disconnected when region closed)

bool Region::IsConnected() {
    return _connected;
}

void Region::WaitForTaskCancellation() { // to interrupt the running jobs in the Region
    _connected = false;
    std::unique_lock lock(GetActiveTaskMutex());
}

std::shared_mutex& Region::GetActiveTaskMutex() {
    return _active_task_mutex;
}

// *************************************************************************
// Apply region to image and return LCRegion, mask or Record

std::shared_ptr<casacore::LCRegion> Region::GetLCRegion(int file_id, std::shared_ptr<casacore::CoordinateSystem> image_csys,
    const casacore::IPosition& image_shape, const StokesSource& stokes_source, bool report_error) {
    // Return lattice-coordinate region applied to image in Frame and/or computed stokes.
    // Returns nullptr if is annotation, is not a closed region (line/polyline), or outside image.
    std::shared_ptr<casacore::LCRegion> lcregion;

    if (IsAnnotation() || IsLineType() || image_shape.empty()) { // no image shape if invalid stokes
        return lcregion;
    }

    if (!IsInReferenceImage(file_id)) {
        return GetRegionConverter()->GetImageRegion(file_id, image_csys, image_shape, stokes_source, report_error);
    }

    // Check cache: LCRegion, flag and file id must be read together
    bool use_cache = stokes_source.IsOriginalImage();
    int lcregion_version(0);
    if (use_cache) {
        std::lock_guard<std::mutex> guard(_lcregion_mutex);
        if (_lcregion_set && _lcregion_file_id == file_id) {
            return _lcregion; // nullptr if outside image
        }
        lcregion_version = _lcregion_version;
    }

    // Create LCRegion from TableRecord
    casacore::TableRecord region_record;
    auto region_state = GetRegionState();
    if (region_state.IsAnnotation() || region_state.IsLineType()) {
        return lcregion;
    }
    if (region_state.reference_file_id != file_id) {
        return GetRegionConverter()->GetImageRegion(file_id, image_csys, image_shape, stokes_source, report_error);
    }
    if (region_state.IsRotbox()) {
        // ControlPointsRecord is unrotated box for export, apply rotation for LCRegion
        region_record = GetRotboxRecordForLCRegion(region_state, image_shape);
    } else {
        region_record = GetControlPointsRecord(region_state, image_shape);
    }

    try {
        lcregion.reset(casacore::LCRegion::fromRecord(region_record, ""));
    } catch (const casacore::AipsError& err) {
        // Region is outside image
    }

    // Cache LCRegion and set flag, unless region changed since the cache was checked
    if (use_cache) {
        std::lock_guard<std::mutex> guard(_lcregion_mutex);
        if (lcregion_version == _lcregion_version) {
            _lcregion = lcregion;
            _lcregion_set = true; // attempt was made even if lcregion failed (outside image)
            _lcregion_file_id = file_id;
        }
    }

    return lcregion;
}

std::shared_ptr<casacore::LCRegion> Region::GetCachedLCRegion(int file_id, const StokesSource& stokes_source) {
    // Return cached LCRegion applied to image
    std::shared_ptr<casacore::LCRegion> lcregion;
    if (!stokes_source.IsOriginalImage()) {
        return lcregion;
    }

    if (IsInReferenceImage(file_id)) {
        std::lock_guard<std::mutex> guard(_lcregion_mutex);
        if (_lcregion_set && _lcregion_file_id == file_id) {
            return _lcregion;
        }
        return lcregion;
    } else {
        return GetRegionConverter()->GetCachedLCRegion(file_id);
    }

    // Not cached
    return lcregion;
}

casacore::ArrayLattice<casacore::Bool> Region::GetImageRegionMask(int file_id) {
    // Return pixel mask for region applied to image.
    // Requires that LCRegion for this file id has been set and cached (via GetImageRegion),
    // else returns empty mask.
    return GetLCRegionMask(GetCachedLCRegion(file_id, StokesSource()));
}

casacore::ArrayLattice<casacore::Bool> Region::GetLCRegionMask(const std::shared_ptr<casacore::LCRegion>& lcregion) {
    // LCRegion is an extension region or a fixed region, depending on whether image is reference or matched.
    // The returned lattice shares the mask of the LCRegion; assigning it to another lattice would copy the mask.
    if (auto extended_region = dynamic_cast<casacore::LCExtension*>(lcregion.get())) {
        return static_cast<const casacore::LCRegionFixed&>(extended_region->region()).getMask();
    }
    if (auto fixed_region = dynamic_cast<casacore::LCRegionFixed*>(lcregion.get())) {
        return fixed_region->getMask();
    }
    return casacore::ArrayLattice<casacore::Bool>();
}

casacore::TableRecord Region::GetImageRegionRecord(
    int file_id, std::shared_ptr<casacore::CoordinateSystem> csys, const casacore::IPosition& image_shape) {
    // Return Record describing any region type applied to image, in pixel coordinates.
    // Can be a line or annotation region. Rotated box is a polygon describing corners *without rotation*, for export.
    casacore::TableRecord record;
    auto region_state = GetRegionState();

    if (file_id == region_state.reference_file_id) {
        record = GetControlPointsRecord(region_state, image_shape);
    } else {
        record = GetRegionConverter()->GetImageRegionRecord(file_id, csys, image_shape);
    }

    if (!record.isDefined("isRegion")) {
        // Record created from control points instead of LCRegion::toRecord
        CompleteRegionRecord(region_state, record, image_shape);
    }
    return record;
}

// ***************************************************************

casacore::TableRecord Region::GetControlPointsRecord(RegionState& region_state, const casacore::IPosition& image_shape) {
    // Return region Record in pixel coords in format of LCRegion::toRecord() from control points.
    // Rotated box is returned as unrotated LCBox, rotation retrieved from RegionState.
    // For rotated box for analytics, use GetRotboxRecordForLCRegion() as polygon.
    casacore::TableRecord record;

    auto region_type = region_state.type;

    switch (region_type) {
        case CARTA::RegionType::POINT:
        case CARTA::RegionType::ANNPOINT: {
            // Box with blc=trc, same ndim as image and all chan/stokes
            auto ndim = image_shape.size();
            casacore::Vector<casacore::Float> blc(ndim, 0.0), trc(ndim, 0.0);
            blc(0) = region_state.control_points[0].x();
            blc(1) = region_state.control_points[0].y();
            trc(0) = region_state.control_points[0].x();
            trc(1) = region_state.control_points[0].y();
            for (size_t i = 2; i < ndim; ++i) {
                trc(i) = image_shape(i) - 1.0f;
            }

            record.define("name", "LCBox");
            record.define("blc", blc);
            record.define("trc", trc);
            break;
        }
        case CARTA::RegionType::RECTANGLE:
        case CARTA::RegionType::ANNRECTANGLE:
        case CARTA::RegionType::ANNTEXT: {
            // Rectangle is LCPolygon with 4 corners; calculate from center and width/height
            casacore::Vector<casacore::Double> x, y;
            bool apply_rotation(false);
            if (region_state.GetRectangleCorners(x, y, apply_rotation)) {
                // LCPolygon::toRecord includes last point as first point to close region
                x.resize(5, true);
                y.resize(5, true);
                x(4) = x(0);
                y(4) = y(0);

                record.define("name", "LCPolygon");
                record.define("x", x);
                record.define("y", y);
            }
            break;
        }
        case CARTA::RegionType::LINE:
        case CARTA::RegionType::POLYLINE:
        case CARTA::RegionType::POLYGON:
        case CARTA::RegionType::ANNLINE:
        case CARTA::RegionType::ANNPOLYLINE:
        case CARTA::RegionType::ANNPOLYGON:
        case CARTA::RegionType::ANNVECTOR:
        case CARTA::RegionType::ANNRULER: {
            // Define "x" and "y" pixel values
            size_t npoints(region_state.control_points.size());
            casacore::Vector<casacore::Float> x(npoints), y(npoints);
            for (size_t i = 0; i < npoints; ++i) {
                x(i) = region_state.control_points[i].x();
                y(i) = region_state.control_points[i].y();
            }

            if (region_type == CARTA::RegionType::POLYGON || region_type == CARTA::RegionType::ANNPOLYGON) {
                // LCPolygon::toRecord includes first point as last point to close region
                x.resize(npoints + 1, true);
                x(npoints) = region_state.control_points[0].x();
                y.resize(npoints + 1, true);
                y(npoints) = region_state.control_points[0].y();

                record.define("name", "LCPolygon");
            } else {
                // CARTA USE ONLY, line region names not in casacore because not an LCRegion
                record.define("name", region_state.GetLineRegionName());
            }
            record.define("x", x);
            record.define("y", y);
            break;
        }
        case CARTA::RegionType::ELLIPSE:
        case CARTA::RegionType::ANNELLIPSE:
        case CARTA::RegionType::ANNCOMPASS: {
            casacore::Vector<casacore::Float> center(2), radii(2);
            center(0) = region_state.control_points[0].x();
            center(1) = region_state.control_points[0].y();
            auto major = region_state.control_points[1].x();
            auto minor = region_state.control_points[1].y();
            auto ellipse_rotation = region_state.rotation;

            // Enforce major > minor (as in WCEllipsoid) for ellipse.
            bool is_compass(region_type == CARTA::RegionType::ANNCOMPASS);
            if (major > minor || is_compass) {
                radii(0) = major;
                radii(1) = minor;
                // carta rotation is from y-axis, ellipse rotation is from x-axis
                ellipse_rotation += 90.0;
            } else {
                // swapping takes care of 90 deg adjustment
                radii(0) = minor;
                radii(1) = major;
            }

            if (region_type == CARTA::RegionType::ANNCOMPASS) {
                record.define("name", "compass");
            } else {
                record.define("name", "LCEllipsoid");
            }
            record.define("center", center);
            record.define("radii", radii);

            // LCEllipsoid measured from major (x) axis
            casacore::Quantity theta = casacore::Quantity(ellipse_rotation, "deg");
            theta.convert("rad");
            record.define("theta", theta.getValue());
            break;
        }
        default: // Annulus not implemented
            break;
    }
    CompleteRegionRecord(region_state, record, image_shape);
    return record;
}

casacore::TableRecord Region::GetRotboxRecordForLCRegion(RegionState& region_state, const casacore::IPosition& image_shape) {
    // Convert rotated box corners to polygon and create LCPolygon-type record
    casacore::TableRecord record;
    casacore::Vector<casacore::Double> x, y;
    if (region_state.GetRectangleCorners(x, y)) {
        // LCPolygon::toRecord includes last point as first point to close region
        x.resize(5, true);
        y.resize(5, true);
        x(4) = x(0);
        y(4) = y(0);

        record.define("name", "LCPolygon");
        record.define("x", x);
        record.define("y", y);
    }
    CompleteRegionRecord(region_state, record, image_shape);
    return record;
}

void Region::CompleteRegionRecord(RegionState& region_state, casacore::TableRecord& record, const casacore::IPosition& image_shape) {
    // Add common Record fields for record defining region
    if (!record.empty()) {
        record.define("isRegion", casacore::RegionType::LC);
        record.define("comment", "");
        record.define("oneRel", false); // control points are 0-based

        if (!image_shape.empty()) {
            casacore::Vector<int> record_shape;
            if (region_state.IsPoint()) {
                // LCBox uses entire image shape
                record_shape = image_shape.asVector();
            } else {
                // Other regions use 2D shape
                record_shape.resize(2);
                record_shape(0) = image_shape(0);
                record_shape(1) = image_shape(1);
            }
            record.define("shape", record_shape);
        }
    }
}
