/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_TILECACHE_H_
#define CARTA_SRC_CACHE_TILECACHE_H_

#include <cstdint>
#include <functional>
#include <list>
#include <unordered_map>
#include <vector>

#include "Cache/TilePool.h"
#include "ImageData/FileLoader.h"
#include "Util/Key.h"

#define MAX_TILE_CACHE_CAPACITY 4096

namespace carta {

using TilePtr = std::shared_ptr<std::vector<float>>;

/** @brief A cache for image tiles.
 *  @details This cache is used instead of a full channel data cache wherever possible if an image's FileLoader reports that it should be used. Currently only the Hdf5Loader implements this. The cache loads full-resolution tiles on demand (one 2x2 chunk at a time), but does not load downsampled tiles internally. Externally downsampled tiles may be inserted into the cache.
 * This cache places no limitations on the Z index, Stokes index or mip of its tiles, and does not invalidate existing tiles if the channel changes. Different instances of this class can store different subsets of tiles. It is the parent object's responsibility to manage how each cache is used.
 * A pool is used to store pointers to reusable tile memory. The same pool can be shared between multiple components.
 * This is an LRU cache: when tile capacity is reached, the least recently used tile is discarded first.
 *  @see FileLoader::UseTileCache
 *  @see TilePool
 */
class TileCache {
public:
    using Key = TileKey;

    /** @brief Default constructor */
    TileCache() {}

    /** @brief Main constructor
     *  @param loader The image loader to use to load chunk data
     *  @param pool The pool used to store reusable tile memory
     */
    TileCache(std::shared_ptr<FileLoader> loader, std::shared_ptr<TilePool> pool) : _loader(loader), _pool(pool) {}

    /** @brief Set the capacity of the cache.
     *  @param capacity The cache capacity
     */
    void SetCapacity(int capacity);

    /** @brief Disable the cache by emptying it and setting its capacity to zero.
     */
    void Reset();

    /** @brief Retrieve a tile from the cache.
     *  @param key The tile key
     *  @details This function locks the cache because it modifies the cache state.
     */
    TilePtr GetTile(Key key);

    /** @brief Insert a tile into the cache.
     *  @param key The tile key
     *  @param tile The tile data
     *  @details This function may be used to add downsampled tiles to the cache. It locks the cache and calls `Insert`.
     */
    void PutTile(Key key, TilePtr tile);

    /** @brief Calculate the key for the chunk that contains the given full-resolution tile
     *  @param tile_key The tile key
     *  @return The chunk key
     *  @details HDF5 files produced by the [fits2idia converter](https://github.com/CARTAvis/fits2idia) currently use a chunk size which is
     * twice the tile size in each dimension. This means that each chunk is a block of 2x2 tiles.
     *  @see LoadChunk
     */
    static Key ChunkKey(Key tile_key);

private:
    using TilePair = std::pair<Key, TilePtr>;
    using TileIter = std::vector<float>::iterator;

    /** @brief Retrieve a tile from the cache.
     *  @param key The tile key
     *  @details This function does not lock the cache, and assumes that the tile is in the cache.
     */
    TilePtr UnsafePeek(Key key);

    /** @brief Update the access time of a tile.
     *  @param key The tile key
     *  @details This function does not lock the cache, and assumes that the tile is in the cache.
     */
    void Touch(Key key);

    /** @brief Insert a tile into the cache.
     *  @param key The tile key
     *  @param tile The tile data
     *  @details This function does not lock the cache. If the tile is already in the cache, it calls `Touch`.
     */
    void Insert(Key key, TilePtr tile);

    /** @brief Load a chunk from the file into the cache.
     *  @param chunk_key The key of the chunk.
     *  @details When a requested tile is not found in the cache, for efficiency we read the entire chunk of data which contains that tile,
     * and add all the tiles contained in the chunk into the cache at once.
     *  @see ChunkKey
     */
    bool LoadChunk(Key chunk_key);

    /** @brief The queue which stores tiles in order of access time. */
    std::list<TilePair> _queue;

    /** @brief The map which stores references to tiles in the queue. */
    std::unordered_map<Key, std::list<TilePair>::iterator> _map;

    /** @brief The maximum number of tiles which may be stored in the cache. */
    int _capacity;

    /** @brief The cache mutex. */
    std::mutex _tile_cache_mutex;

    /** @brief A weak pointer to the file loader to use to load chunk data. */
    std::weak_ptr<FileLoader> _loader;

    /** @brief The pool used to store reusable tile memory. */
    std::weak_ptr<TilePool> _pool;

    /** @brief The vector used to store chunk data. */
    std::vector<float> _chunk;
};

} // namespace carta

#endif // CARTA_SRC_CACHE_TILECACHE_H_
