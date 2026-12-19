/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

// # FileExtInfoLoader.h: load FileInfoExtended fields for all supported file types

#ifndef CARTA_SRC_FILELIST_FILEEXTINFOLOADER_H_
#define CARTA_SRC_FILELIST_FILEEXTINFOLOADER_H_

#include <map>
#include <string>
#include <utility>
#include <vector>

#include <casacore/casa/Arrays/IPosition.h>
#include <casacore/casa/Utilities/DataType.h>
#include <casacore/fits/FITS/hdu.h>
#include <casacore/images/Images/ImageFITSConverter.h>
#include <casacore/images/Images/ImageInterface.h>

#include <carta-protobuf/file_info.pb.h>
#include "ImageData/FileLoader.h"
#include "ImageData/Fits/CompressedFits.h"
#include "ImageData/Zarr/CartaZarrImage.h"

namespace carta {

class FileExtInfoLoader {
public:
    FileExtInfoLoader(std::shared_ptr<FileLoader> loader);

    // Fill extended file info for all FITS image hdus
    bool FillFitsFileInfoMap(
        std::map<std::string, CARTA::FileInfoExtended>& hdu_info_map, const std::string& filename, std::string& message);

    // Fill extended file info for specified hdu
    bool FillFileExtInfo(CARTA::FileInfoExtended& extended_info, const std::string& filename, const std::string& hdu, std::string& message);

private:
    bool FillFileInfoFromImage(CARTA::FileInfoExtended& ext_info, const std::string& hdu, std::string& message);
    void StripHduName(std::string& hdu); // remove extension name

    // Header entries
    casacore::Vector<casacore::String> FitsHeaderStrings(casacore::String& name, unsigned int hdu);
    bool GetFITSHeader(std::shared_ptr<casacore::ImageInterface<float>> image, const std::string& hdu, casacore::ImageFITSHeaderInfo& fhi,
        casacore::String& error_string);
    void AddEntriesFromHeaderStrings(
        const casacore::Vector<casacore::String>& headers, const std::string& hdu, CARTA::FileInfoExtended& extended_info);
    CARTA::HeaderEntry* AddNumericHeaderEntry(
        CARTA::FileInfoExtended& extended_info, const casacore::String& name, casacore::String& value);
    void FitsHeaderInfoToHeaderEntries(casacore::ImageFITSHeaderInfo& fhi, CARTA::FileInfoExtended& extended_info);

    // Computed entries
    void AddDataTypeEntry(CARTA::FileInfoExtended& extended_info, casacore::DataType data_type, casacore::DataType equivalent_type);
    void AddShapeEntries(CARTA::FileInfoExtended& extended_info, const casacore::IPosition& shape, const AxesInfo& axes,
        casacore::Vector<casacore::String>& axes_names, const std::vector<StorageEntry>& storage_entries = {});
    void AddInitialComputedEntries(const std::string& hdu, CARTA::FileInfoExtended& extended_info, const std::string& filename,
        AxesInfo& axes, CompressedFits* compressed_fits = nullptr);
    void AddComputedEntries(CARTA::FileInfoExtended& extended_info, casacore::ImageInterface<float>* image, const AxesInfo& axes,
        bool use_image_for_entries, bool is_history_beam);
    void AddComputedEntriesFromHeaders(
        CARTA::FileInfoExtended& extended_info, const AxesInfo& axes, CompressedFits* compressed_fits = nullptr);
    void AddBeamEntry(CARTA::FileInfoExtended& extended_info, const casacore::ImageBeamSet& beam_set,
        const casacore::Vector<casacore::String>& stokes_names, bool is_history_beam);
    void AddBeamEntry(CARTA::FileInfoExtended& extended_info, const casacore::GaussianBeam& gaussian_beam, const std::string& entry_name,
        bool is_history_beam);
    void AddStokesBeamEntries(CARTA::FileInfoExtended& extended_info,
        std::vector<std::pair<std::string, casacore::GaussianBeam>>& beam_list, bool is_history_beam);
    void AddCoordRanges(
        CARTA::FileInfoExtended& extended_info, const casacore::CoordinateSystem& coord_system, const casacore::IPosition& image_shape);

    // Convert MVAngle to string; returns Quantity string if not direction
    std::string MakeAngleString(const std::string& type, double val, const std::string& unit);

    // Convert Quantities and return formatted string
    std::string ConvertCoordsToDeg(const std::string& type, const casacore::Quantity& coord);
    std::string ConvertIncrementToArcsec(const casacore::Quantity& inc0, const casacore::Quantity& inc1);

    void GetCoordNames(std::string& ctype1, std::string& ctype2, std::string& radesys, std::string& projection);
    void SplitCtypeDescriptor(std::string& ctype, std::string& descriptor);

    std::shared_ptr<FileLoader> _loader;
    CARTA::FileType _type;
};

// Keeps the first header entry of each name. casacore writes the cards of the image, such as BMAJ from the
// beam, before the user keywords of a Zarr store. A user keyword with the same name is left out.
void RemoveRepeatedHeaderEntries(CARTA::FileInfoExtended& extended_info);

// Appends each of a Zarr image's notes to the comment of the computed entries it is about, found by the
// names FileExtInfoLoader gives them. A note with no such entry is left out here; the image logs every
// note when it opens.
void AnnotateEntries(CARTA::FileInfoExtended& extended_info, const std::vector<ZarrNote>& notes);

} // namespace carta

#endif // CARTA_SRC_FILELIST_FILEEXTINFOLOADER_H_
