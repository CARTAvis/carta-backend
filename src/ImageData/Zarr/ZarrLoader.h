/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_ZARR_ZARRLOADER_H_
#define CARTA_SRC_IMAGEDATA_ZARR_ZARRLOADER_H_

#include <string>

#include "../FileLoader.h"
#include "ZarrStores.h"

namespace carta {

class ZarrLoader : public FileLoader {
public:
    explicit ZarrLoader(const std::string& filename, ZarrUse use = ZarrUse::display);

protected:
    void AllocateImage(const std::string& hdu) override;

private:
    ZarrUse _use;
};

} // namespace carta

#endif // CARTA_SRC_IMAGEDATA_ZARR_ZARRLOADER_H_
