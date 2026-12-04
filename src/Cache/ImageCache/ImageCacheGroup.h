/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_CACHE_IMAGECACHE_IMAGECACHEGROUP_H_
#define CARTA_SRC_CACHE_IMAGECACHE_IMAGECACHEGROUP_H_

namespace carta {

class ImageCacheGroup {
    ImageCacheGroup(){};
    ImageCacheGroup(std::shared_ptr<FileLoader> loader) : _loader(loader) {}
    virtual ~ImageCacheGroup() = default;

protected:
};

} // namespace carta

#endif // CARTA_SRC_CACHE_IMAGECACHE_IMAGECACHEGROUP_H_
