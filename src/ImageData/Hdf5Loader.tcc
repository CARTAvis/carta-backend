/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_HDF5LOADER_TCC_
#define CARTA_SRC_IMAGEDATA_HDF5LOADER_TCC_

#include "Util/Image.h"

namespace carta {

// This is necessary on some systems where the compiler
// cannot infer the implicit cast to the enum class's
// underlying type (e.g. MacOS, CentOS7).
struct EnumClassHash {
    template <typename T>
    using utype_t = typename std::underlying_type<T>::type;

    template <typename T>
    utype_t<T> operator()(T t) const {
        return static_cast<utype_t<T>>(t);
    }
};

// Reads a dataset as type T. HDF5 converts from the number type in the file.
template <typename T>
std::unique_ptr<casacore::ArrayBase> Hdf5Loader::GetStatsDataTyped(FileInfo::Data ds) {
    auto image = GetImage();
    if (!image) {
        throw casacore::HDF5Error("Cannot get dataset " + DataSetToString(ds) + " from invalid image.");
    }

    auto shape = GetStatsDataShape(ds);
    if (shape.empty()) { // scalar dataset
        shape = casacore::IPosition(1, 1);
    }
    auto data = std::make_unique<casacore::Array<T>>(shape, T(0));

    CartaHdf5Image* hdf5_image = dynamic_cast<CartaHdf5Image*>(image.get());
    casacore::HDF5DataType data_type((T*)0);
    hid_t data_set = H5Dopen2(hdf5_image->Group()->getHid(), DataSetToString(ds).c_str(), H5P_DEFAULT);
    herr_t status = H5Dread(data_set, data_type.getHidMem(), H5S_ALL, H5S_ALL, H5P_DEFAULT, data->data());
    H5Dclose(data_set);
    if (status < 0) {
        throw casacore::HDF5Error("Cannot read dataset " + DataSetToString(ds) + ".");
    }
    return data;
}

} // namespace carta

#endif // CARTA_SRC_IMAGEDATA_HDF5LOADER_TCC_
