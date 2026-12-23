/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

// RegionStatistics.h: class for handling requirements and data streams for region statistics

#ifndef CARTA_SRC_REGION_REGIONANALYSIS_REGIONSTATISTICS_H_
#define CARTA_SRC_REGION_REGIONANALYSIS_REGIONSTATISTICS_H_

#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "Cache/RequirementsCache.h"
#include "Frame/Frame.h"

namespace carta {

class RegionStatistics {
public:
    /** @brief Default constructor. */
    RegionStatistics() = default;

    /**
     * @brief Constructor which sets stats configurations.
     * @param region_id Region id for statistics
     * @param file_id File id for image frame
     * @param configs Stats configurations
     */
    RegionStatistics(int region_id, int file_id, const std::vector<CARTA::SetStatsRequirements_StatsConfig>& configs);

    /**
     * @brief Set statistics configurations.
     * @param file_id File id for image frame
     * @param configs Stats configurations
     */
    void SetConfigurations(int file_id, const std::vector<CARTA::SetStatsRequirements_StatsConfig>& configs);

    /**
     * @brief Get statistics configurations for file id.
     * @param[in] file_id File id for image frame
     * @param[out] configs Statistics configurations
     * @return Whether configs exist for file id
     */
    bool GetConfigurations(int file_id, std::vector<CARTA::SetStatsRequirements_StatsConfig>& configs);

    /**
     * @brief Get file ids in configurations which match file id.
     * @param file_id File id for image frame
     * @return File ids
     */
    std::vector<int> GetConfigFileIds(int file_id);

    /**
     * @brief Look up statistics for the region version observed before getting its geometry.
     * @param file_id File id for image frame
     * @param stokes_source Struct describing stokes and z range
     * @param region_version Geometry version from Region::GetRegionVersion()
     * @return Cache entry
     */
    std::shared_ptr<StatsCache> GetCacheEntry(int file_id, const StokesSource& stokes_source, int region_version);

    /**
     * @brief Add cached or calculated statistics to message.
     * @param[in] file_id File id for image frame
     * @param[in] frame Image frame
     * @param[in] config Statistics configuration
     * @param[in] stokes_region Struct holding image region and struct describing stokes and z range
     * @param[in] cache Cache entry from GetCacheEntry. Only the required statistics that it does not have are calculated and added.
     * @param[in, out] stats_data_message Region stats data message
     * @param[in] is_cancelled Stops the calculation when it returns true. Closing the file of the frame stops it too.
     * @return Whether statistics were added
     */
    bool GetRegionStatsData(int file_id, std::shared_ptr<Frame> frame, const CARTA::SetStatsRequirements_StatsConfig& config,
        StokesRegion& stokes_region, std::shared_ptr<StatsCache> cache, CARTA::RegionStatsData& stats_data_message,
        const std::function<bool()>& is_cancelled = nullptr);

    /**
     * @brief Mutex to hold while checking that the region is unchanged and sending a result, so a result for an old region state
     * is not sent after one for the new state.
     */
    std::mutex& GetSendMutex();

    /** @brief Clear cache when region changes. */
    void ClearCache();

    /** @brief Clear configurations and cache for file id. */
    void ClearFileConfigsCache(int file_id);

private:
    /** @brief Region id for this object, for config and cache ids. */
    int _region_id;

    /** @brief Requirements map. */
    std::unordered_map<ConfigId, RegionStatsConfig> _configs;
    std::mutex _config_mutex;

    /** @brief Cache to hold calculations. Entries are shared so a thread can finish using one after the cache is cleared. */
    std::unordered_map<CacheId, std::shared_ptr<StatsCache>> _cache;
    int _cache_version = 0;
    std::mutex _cache_mutex; // protects the map only; entries have their own mutex

    std::mutex _send_mutex;
};

} // namespace carta

#endif // CARTA_SRC_REGION_REGIONANALYSIS_REGIONSTATISTICS_H_
