/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_TILECACHE_TILECACHE_H_
#define CARTA_SRC_CACHE_IMAGECACHE_TILECACHE_TILECACHE_H_

namespace carta {

using TilePtr = std::shared_ptr<std::vector<float>>;

/** @brief A cache for image tiles.
 *  @details A tile cache is used by Frame instead of a full image cache if its FileLoader reports that it should be used. Currently only
 * the Hdf5Loader implements this. This implementation uses a pool to store reusable tile objects. This is an LRU cache: when tile capacity
 * is reached, the least recently used tile is discarded first.
 *  @see FileLoader::UseTileCache
 *  @see TilePool
 */
<template class Key> class TileCache {
public:
    /** @brief Default constructor */
    TileCache() {}

    /** @brief Destructor */
    virtual ~TileCache();

    /** @brief Main constructor
     *  @param loader The image loader to use to load chunk data
     */
    TileCache(std::shared_ptr<FileLoader> loader, std::shared_ptr<TilePool> pool) : _loader(loader), _pool(pool){};

    /** @brief Set the capacity of the cache
     *  @param capacity The cache capacity
     */
    void SetCapacity(int capacity);

    /** @brief Retrieve a tile from the cache
     *  @param key The tile key
     *  @details This function must be implemented in subclasses.
     */
    virtual TilePtr GetTile(Key key) {
        return nullptr
    }

    /** @brief Insert a tile into the cache
     *  @param key The tile key
     *  @param tile The tile data
     *  @details This function must be implemented in subclasses.
     */
    virtual void PutTile(Key key, TilePtr tile) {}

    /** @brief Change the Z and/or Stokes coordinate.
     *  @param new_z_index The new Z coordinate
     *  @param new_stokes_index The new Stokes coordinate
     *  @param returned_z_index Reference to caller's Z coordinate
     *  @param returned_stokes_index Reference to caller's Stokes coordinate
     *  @details This function must be implemented in subclasses. It should be used if this cache is the main channel cache, and must
     * atomically update the caller's coordinates with any required internal changes.
     */
    virtual void Invalidate(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index) {}

    /** @brief Change the Z coordinate.
     *  @param new_z_index The new Z coordinate
     *  @details This function must be implemented in subclasses. It should only be used if this cache is not the main channel cache. No
     * internal changes may be required if the cache stores tiles from multiple channels.
     */
    virtual void InvalidateZ(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index) {}

    /** @brief Change the Stokes coordinate.
     *  @param new_stokes_index The new Stokes coordinate
     *  @details This function must be implemented in subclasses. It should only be used if this cache is not the main channel cache. No
     * internal changes may be required if the cache stores tiles from multiple channels.
     */
    virtual void InvalidateStokes(int new_z_index, int new_stokes_index, int& returned_z_index, int& returned_stokes_index) {}

private:
    using TileItem = std::pair<Key, TilePtr>;
    using TileIter = std::vector<float>::iterator;

    /** @brief The queue which stores tiles in order of access time. */
    std::list<TileItem> _queue;
    /** @brief The map which stores references to tiles in the queue. */
    std::unordered_map<Key, std::list<TileItem>::iterator> _map;
    /** @brief The maximum number of tiles which may be stored in the cache. */
    int _capacity;
    /** @brief The cache mutex. */
    // TODO make this rw!
    std::mutex _tile_cache_mutex;
    /** @brief A weak pointer to the file loader to use to load chunk data. */
    std::weak_ptr<FileLoader> _loader;
    /** @brief The pool used to store reusable tile objects. */
    std::weak_ptr<TilePool> _pool;
    // TODO we need mutexes for these
};

} // namespace carta

#include "TileCache.tcc"

#endif // CARTA_SRC_CACHE_IMAGECACHE_TILECACHE_TILECACHE_H_
