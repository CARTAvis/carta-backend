/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

// # Region.h: class for managing 2D region parameters in reference image

#ifndef CARTA_SRC_REGION_REGION_H_
#define CARTA_SRC_REGION_REGION_H_

#include <atomic>
#include <shared_mutex>
#include <string>
#include <vector>

#include <casacore/coordinates/Coordinates/CoordinateSystem.h>
#include <casacore/lattices/LRegions/LCRegion.h>
#include <casacore/lattices/Lattices/ArrayLattice.h>
#include <casacore/tables/Tables/TableRecord.h>

#include "RegionConverter.h"
#include "RegionState.h"
#include "Util/Stokes.h"

namespace carta {

class Region {
public:
    Region(const RegionState& state, std::shared_ptr<casacore::CoordinateSystem> csys);

    inline bool IsValid() {
        return _valid;
    };

    // Set new region parameters. Returns false, and keeps the existing state, if the new state is not valid or if the reference file
    // changed without a coordinate system.
    // If region_changed is given, it is set to whether the reference file, type, control points or rotation changed, for this update.
    bool UpdateRegion(const RegionState& state, bool* region_changed = nullptr, std::shared_ptr<casacore::CoordinateSystem> csys = nullptr);

    // RegionState accessors, including region type information
    inline RegionState GetRegionState() {
        std::lock_guard<std::mutex> guard(_region_state_mutex);
        RegionState region_state = _region_state;
        return region_state;
    }

    inline bool IsPoint() {
        return GetRegionState().IsPoint();
    }

    inline bool IsLineType() {
        // Not closed region defined by 2 or more points (includes annotation)
        return GetRegionState().IsLineType();
    }

    inline bool IsInReferenceImage(int file_id) {
        return file_id == GetRegionState().reference_file_id;
    }

    inline bool IsAnnotation() {
        return GetRegionState().IsAnnotation();
    }

    inline std::shared_ptr<casacore::CoordinateSystem> CoordinateSystem() {
        std::lock_guard<std::mutex> guard(_region_state_mutex);
        return _coord_sys;
    }

    // Communication
    bool IsConnected();
    void WaitForTaskCancellation();
    std::shared_mutex& GetActiveTaskMutex();

    // LCRegion and mask for region applied to image.  Must be a closed region (not line) and not annotation.
    std::shared_ptr<casacore::LCRegion> GetLCRegion(int file_id, std::shared_ptr<casacore::CoordinateSystem> image_csys,
        const casacore::IPosition& image_shape, const StokesSource& stokes_source = StokesSource(), bool report_error = true);
    casacore::ArrayLattice<casacore::Bool> GetImageRegionMask(int file_id);
    static casacore::ArrayLattice<casacore::Bool> GetLCRegionMask(const std::shared_ptr<casacore::LCRegion>& lcregion);

    // Record for region applied to image, for export.  Not for converting to LCRegion for analytics.
    casacore::TableRecord GetImageRegionRecord(
        int file_id, std::shared_ptr<casacore::CoordinateSystem> csys, const casacore::IPosition& shape);

private:
    // Check region state: number of points for region type, finite values, and finite rotation
    bool CheckRegionState(const RegionState& state);
    bool CheckPoints(const std::vector<CARTA::Point>& points, CARTA::RegionType type);
    bool PointsFinite(const std::vector<CARTA::Point>& points);

    // Cached LCRegion
    void ResetRegionCache(); // caller must hold _lcregion_mutex and _region_converter_mutex
    std::shared_ptr<casacore::LCRegion> GetCachedLCRegion(int file_id, const StokesSource& stokes_source);

    // Record in pixel coordinates from control points, for reference image
    casacore::TableRecord GetControlPointsRecord(RegionState& region_state, const casacore::IPosition& shape);
    casacore::TableRecord GetRotboxRecordForLCRegion(RegionState& region_state, const casacore::IPosition& shape);
    void CompleteRegionRecord(RegionState& region_state, casacore::TableRecord& record, const casacore::IPosition& image_shape);

    // Coordinate system of reference image (guarded by _region_state_mutex)
    std::shared_ptr<casacore::CoordinateSystem> _coord_sys;

    // Region parameters
    RegionState _region_state;
    std::mutex _region_state_mutex;

    // Region flags
    const bool _valid; // Set at construction. An invalid update is rejected.

    // Region applied to reference image
    std::shared_ptr<casacore::LCRegion> _lcregion;
    std::mutex _lcregion_mutex; // protects _lcregion, _lcregion_set, _lcregion_file_id and _lcregion_version
    bool _lcregion_set;         // may be nullptr if outside image
    int _lcregion_file_id = -1; // reference_file_id for which _lcregion was cached
    int _lcregion_version = 0;  // incremented when region changes

    // Converter to handle region applied to matched image
    // Access only through GetRegionConverter() and ResetRegionCache(), with _region_converter_mutex held
    // shared_ptr so a caller keeps its converter alive if the cache is reset during a conversion
    std::shared_ptr<RegionConverter> _region_converter;
    std::mutex _region_converter_mutex;
    std::shared_ptr<RegionConverter> GetRegionConverter();

    // Communication:
    // Use a shared lock for long time calculations, use an exclusive lock for the object destruction
    mutable std::shared_mutex _active_task_mutex;
    std::atomic<bool> _connected = true;
};

} // namespace carta

#endif // CARTA_SRC_REGION_REGION_H_
