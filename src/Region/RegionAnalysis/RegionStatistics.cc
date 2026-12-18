/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

// RegionStatistics.cc: Calculate statistics for a region in a frame

#include "RegionStatistics.h"

#include "Util/File.h"
#include "Util/Message.h"

using namespace carta;

RegionStatistics::RegionStatistics(int region_id, int file_id, const std::vector<CARTA::SetStatsRequirements_StatsConfig>& configs)
    : _region_id(region_id) {
    SetConfigurations(file_id, configs);
}

void RegionStatistics::SetConfigurations(int file_id, const std::vector<CARTA::SetStatsRequirements_StatsConfig>& configs) {
    ConfigId config_id(file_id, _region_id);
    std::lock_guard<std::mutex> config_lock(_config_mutex);
    _configs[config_id].configs = configs;
}

bool RegionStatistics::GetConfigurations(int file_id, std::vector<CARTA::SetStatsRequirements_StatsConfig>& configs) {
    ConfigId config_id(file_id, _region_id);
    std::lock_guard<std::mutex> config_lock(_config_mutex);
    if (_configs.find(config_id) != _configs.end()) {
        configs = _configs.at(config_id).configs;
        return true;
    }
    return false;
}

std::vector<int> RegionStatistics::GetConfigFileIds(int file_id) {
    std::vector<int> file_ids;
    std::lock_guard<std::mutex> config_lock(_config_mutex);
    for (const auto& [config_id, _] : _configs) {
        if ((file_id == ALL_FILES) || (config_id.file_id == file_id)) {
            file_ids.push_back(config_id.file_id);
        }
    }
    return file_ids;
}

std::shared_ptr<StatsCache> RegionStatistics::GetCacheEntry(int file_id, const StokesSource& stokes_source, int region_version) {
    CacheId cache_id(file_id, _region_id, stokes_source.stokes, stokes_source.z_range.from);
    std::lock_guard<std::mutex> cache_lock(_cache_mutex);
    // UpdateRegion makes the new geometry visible before RegionHandler clears the analysis caches.
    if (region_version < _cache_version) {
        return std::make_shared<StatsCache>(); // a delayed reader must not replace the newer cache
    }
    if (region_version != _cache_version) {
        _cache.clear();
        _cache_version = region_version;
    }
    auto& cache_entry = _cache[cache_id];
    if (!cache_entry) {
        cache_entry = std::make_shared<StatsCache>();
    }
    return cache_entry;
}

bool RegionStatistics::GetRegionStatsData(int file_id, std::shared_ptr<Frame> frame, const CARTA::SetStatsRequirements_StatsConfig& config,
    StokesRegion& stokes_region, std::shared_ptr<StatsCache> cache, CARTA::RegionStatsData& stats_data_message) {
    bool success(false);
    int z(stokes_region.stokes_source.z_range.from);
    int stokes_index(stokes_region.stokes_source.stokes);
    stats_data_message = Message::RegionStatsData(file_id, _region_id, z, stokes_index);

    // Set required stats types
    std::vector<CARTA::StatsType> required_stats;
    for (int i = 0; i < config.stats_types_size(); ++i) {
        required_stats.push_back(config.stats_types(i));
    }
    if (required_stats.empty()) {
        return true;
    }

    // Use cached stats if valid and they have every required type (shared lock allows concurrent readers)
    {
        std::shared_lock read_lock(cache->mutex);
        if (cache->valid && cache->HasStats(required_stats)) {
            FillStatistics(stats_data_message, required_stats, cache->stats); // Message helper
            return true;
        }
    } // release read lock before requesting write lock

    // Hold write lock for the whole calculation, so other threads wait for the result instead of reading partial data
    std::unique_lock write_lock(cache->mutex);

    // Check again: another thread may have calculated it while this one waited
    if (cache->valid && cache->HasStats(required_stats)) {
        FillStatistics(stats_data_message, required_stats, cache->stats); // Message helper
        return true;
    }

    if (!stokes_region.image_region.isLCRegion()) {
        // region outside image: NaN results
        std::map<CARTA::StatsType, double> stats_results;
        for (const auto& carta_stat : required_stats) {
            if (carta_stat == CARTA::StatsType::NumPixels) {
                stats_results[carta_stat] = 0.0;
            } else {
                stats_results[carta_stat] = DOUBLE_NAN;
            }
        }
        FillStatistics(stats_data_message, required_stats, stats_results); // Message helper
        return true;
    }

    // Calculate the stats types that are not cached
    std::vector<CARTA::StatsType> missing_stats;
    for (const auto& type : required_stats) {
        if (!cache->valid || (cache->stats.find(type) == cache->stats.end())) {
            missing_stats.push_back(type);
        }
    }

    bool per_z(false);
    std::map<CARTA::StatsType, std::vector<double>> stats_map;
    if (frame->GetRegionStats(stokes_region, missing_stats, per_z, stats_map)) {
        // cache results with the types cached before; on failure the entry is unchanged and the next thread recalculates
        if (!cache->valid) {
            cache->stats.clear();
        }
        for (const auto& [type, statistic] : stats_map) {
            cache->stats[type] = statistic[0];
        }
        cache->valid = true;

        // add values to message
        FillStatistics(stats_data_message, required_stats, cache->stats); // Message helper
        return true;
    }

    return false;
}

std::mutex& RegionStatistics::GetSendMutex() {
    return _send_mutex;
}

void RegionStatistics::ClearCache() {
    // Only removes entries from the map: a thread still using an entry keeps it alive, and is not told that the region changed
    std::lock_guard<std::mutex> cache_lock(_cache_mutex);
    _cache.clear();
}

void RegionStatistics::ClearFileConfigsCache(int file_id) {
    std::scoped_lock lock(_config_mutex, _cache_mutex);
    for (auto it = _configs.begin(); it != _configs.end();) {
        if ((*it).first.file_id == file_id) {
            it = _configs.erase(it);
        } else {
            ++it;
        }
    }

    for (auto it = _cache.begin(); it != _cache.end();) {
        if ((*it).first.file_id == file_id) {
            it = _cache.erase(it);
        } else {
            ++it;
        }
    }
}
