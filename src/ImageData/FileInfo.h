/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_FILEINFO_H_
#define CARTA_SRC_IMAGEDATA_FILEINFO_H_

#include <map>
#include <mutex>
#include <vector>

#include <casacore/casa/Arrays/ArrayLogical.h>
#include <casacore/images/Images/ImageInterface.h>
#include <casacore/images/Images/SubImage.h>

#include <carta-protobuf/defs.pb.h>

#include "Util/Image.h"

namespace carta {
namespace FileInfo {

struct ImageStats {
    std::map<CARTA::StatsType, double> basic_stats;

    std::vector<float> percentiles;
    std::vector<float> percentile_ranks;
    std::vector<int64_t> histogram_bins;

    bool valid = false;
    // Remove this check when we drop support for the old schema.
    bool full = false;
};

struct RegionStatsId {
    int region_id;
    int stokes;

    RegionStatsId() {}

    RegionStatsId(int region_id, int stokes) : region_id(region_id), stokes(stokes) {}

    bool operator<(const RegionStatsId& rhs) const {
        return (region_id < rhs.region_id) || ((region_id == rhs.region_id) && (stokes < rhs.stokes));
    }
};

struct RegionSpectralStats {
    // Not changed after construction
    casacore::IPosition origin;
    casacore::Array<casacore::Bool> mask; // shares the mask of the LCRegion
    AxisRange z_range;

    std::mutex mutex; // protects the members below; lock before the image mutex
    std::map<CARTA::StatsType, std::vector<double>> stats;
    bool completed = false;
    size_t latest_x = 0;

    RegionSpectralStats() {}

    RegionSpectralStats(const casacore::IPosition& origin, const casacore::Array<casacore::Bool>& mask, const AxisRange& z_range)
        : origin(origin), mask(mask), z_range(z_range) {
        int num_channels(z_range.to - z_range.from + 1);
        std::vector<CARTA::StatsType> supported_stats = {CARTA::StatsType::NumPixels, CARTA::StatsType::NanCount, CARTA::StatsType::Sum,
            CARTA::StatsType::Mean, CARTA::StatsType::RMS, CARTA::StatsType::Sigma, CARTA::StatsType::SumSq, CARTA::StatsType::Min,
            CARTA::StatsType::Max, CARTA::StatsType::Extrema, CARTA::StatsType::FluxDensity};

        for (auto& s : supported_stats) {
            stats.emplace(std::piecewise_construct, std::make_tuple(s), std::make_tuple(num_channels));
        }
    }

    // Compares the mask too, because a region can change and keep its bounding box
    bool IsValid(const casacore::IPosition& origin, const casacore::Array<casacore::Bool>& mask, const AxisRange& z_range) const {
        if (!origin.isEqual(this->origin) || !(z_range == this->z_range) || !mask.shape().isEqual(this->mask.shape())) {
            return false;
        }
        return mask.data() == this->mask.data() || casacore::allEQ(mask, this->mask); // usually the same mask
    }
    bool IsCompleted() {
        return completed;
    }
};

enum class Data : uint32_t {
    // Main dataset
    Image,
    // Possible aliases to main dataset
    XY,
    XYZ,
    XYZW,
    // Possible swizzled datasets
    YX,
    ZYX,
    ZYXW,
    // Alias to swizzled dataset
    SWIZZLED,
    // Statistics tables
    STATS,
    RANKS,
    STATS_2D,
    STATS_2D_MIN,
    STATS_2D_MAX,
    STATS_2D_SUM,
    STATS_2D_SUMSQ,
    STATS_2D_NANS,
    STATS_2D_HIST,
    STATS_2D_PERCENT,
    STATS_3D,
    STATS_3D_MIN,
    STATS_3D_MAX,
    STATS_3D_SUM,
    STATS_3D_SUMSQ,
    STATS_3D_NANS,
    STATS_3D_HIST,
    STATS_3D_PERCENT,
    // Mask
    MASK
};

inline casacore::uInt GetFitsHdu(const std::string& hdu) {
    // convert from string to casacore unsigned int
    casacore::uInt hdu_num(0);
    if (!hdu.empty() && hdu != "0") {
        casacore::String cc_hdu(hdu);
        cc_hdu.fromString(hdu_num, true);
    }
    return hdu_num;
}

} // namespace FileInfo
} // namespace carta

#endif // CARTA_SRC_IMAGEDATA_FILEINFO_H_
