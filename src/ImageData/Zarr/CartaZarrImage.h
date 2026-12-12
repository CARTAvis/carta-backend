/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_ZARR_CARTAZARRIMAGE_H_
#define CARTA_SRC_IMAGEDATA_ZARR_CARTAZARRIMAGE_H_

#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <carta-zarr/carta_zarr.h>
#include <casacore/images/Images/ImageInterface.h>
#include <casacore/lattices/Lattices/TiledShape.h>

#include "ZarrCasacore.h"
#include "ZarrStores.h"

namespace carta {

// One line of a Zarr image's storage layout, for the file info.
// `is_shape` is true for a chunk shape or a shard shape, for example "[512, 512, 4, 1]".
// The numbers of such a shape are in the same axis order as the image shape.
// So the file info labels them with the same axis names as the image shape.
struct StorageEntry {
    std::string name;
    std::string value;
    bool is_shape = false;
};

// An XRADIO image of the sky or of the aperture plane, in CARTA's axis order: spatial X, spatial Y,
// spectral, polarization. A time axis is only accepted with a single time.
class CartaZarrImage : public casacore::ImageInterface<float> {
public:
    explicit CartaZarrImage(const std::string& filename, const std::string& image_id = {}, ZarrUse use = ZarrUse::display);
    CartaZarrImage(const CartaZarrImage& other) = default;

    casacore::String imageType() const override;
    casacore::String name(bool stripPath = false) const override;
    casacore::IPosition shape() const override;
    casacore::Bool ok() const override;
    casacore::DataType dataType() const override;
    casacore::DataType InternalDataType() const;
    // The name of the stored type when casacore has no type for it, such as "float16", otherwise empty
    std::string StoredTypeName() const;
    casacore::Bool doGetSlice(casacore::Array<float>& buffer, const casacore::Slicer& section) override;
    void doPutSlice(const casacore::Array<float>& buffer, const casacore::IPosition& where, const casacore::IPosition& stride) override;
    const casacore::LatticeRegion* getRegionPtr() const override;
    void resize(const casacore::TiledShape& newShape) override;
    casacore::ImageInterface<float>* cloneII() const override;

    std::vector<StorageEntry> GetStorageInfo() const;
    // carta-zarr's diagnostics on the image and the notes made while describing it to casacore
    const std::vector<ZarrNote>& Notes() const {
        return _notes;
    }

private:
    void SetUpImage();
    // The beams of the first time slice, unless the store has no beam table or one casacore refuses
    std::optional<casacore::ImageBeamSet> ReadBeamSet();
    // Logs each note and keeps it for the file info
    void AddNotes(std::vector<ZarrNote> notes);

    std::string _filename;
    // Keeps the shared context and its cache while the image or a copy of it is open. Null for ZarrUse::file_info.
    std::shared_ptr<const carta::zarr::Context> _zarr_context;
    std::optional<carta::zarr::Image> _zarr_image;
    // CARTA's four axes in CARTA's order; see CartaShape in ZarrStores.h
    casacore::IPosition _shape;
    std::vector<ZarrNote> _notes;
};

} // namespace carta

#endif // CARTA_SRC_IMAGEDATA_ZARR_CARTAZARRIMAGE_H_
