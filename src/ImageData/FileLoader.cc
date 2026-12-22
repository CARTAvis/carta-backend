/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "FileLoader.h"

#include <cmath>

#include <casacore/images/Images/SubImage.h>
#include <casacore/lattices/Lattices/MaskedLatticeIterator.h>

#include "ImageStats/StatsCalculator.h"
#include "Logger/Logger.h"
#include "Util/File.h"
#include "Util/Nan.h"

#include "CasaLoader.h"
#include "CompListLoader.h"
#include "ConcatLoader.h"
#include "ExprLoader.h"
#include "FitsLoader.h"
#include "Hdf5Loader.h"
#include "ImagePtrLoader.h"
#include "MiriadLoader.h"
#include "PolarizationCalculator.h"

using namespace carta;

std::shared_ptr<FileLoader> FileLoader::GetLoader(const std::string& filename, const std::string& directory) {
    if (!directory.empty()) {
        // filename is LEL expression for image(s) in directory
        return std::make_shared<ExprLoader>(filename, directory);
    } else if (IsCompressedFits(filename)) {
        return std::make_shared<FitsLoader>(filename, true);
    } else if (IsRemoteHttpFile(filename)) {
        return std::make_shared<FitsLoader>(filename, false, true);
    }

    switch (CasacoreImageType(filename)) {
        case casacore::ImageOpener::AIPSPP:
            return std::make_shared<CasaLoader>(filename);
        case casacore::ImageOpener::FITS:
            return std::make_shared<FitsLoader>(filename);
        case casacore::ImageOpener::MIRIAD:
            return std::make_shared<MiriadLoader>(filename);
        case casacore::ImageOpener::GIPSY:
            break;
        case casacore::ImageOpener::CAIPS:
            break;
        case casacore::ImageOpener::NEWSTAR:
            break;
        case casacore::ImageOpener::HDF5:
            return std::make_shared<Hdf5Loader>(filename);
        case casacore::ImageOpener::IMAGECONCAT:
            return std::make_shared<ConcatLoader>(filename);
        case casacore::ImageOpener::IMAGEEXPR:
            return std::make_shared<ExprLoader>(filename);
        case casacore::ImageOpener::COMPLISTIMAGE:
            return std::make_shared<CompListLoader>(filename);
        default:
            break;
    }
    return nullptr;
}

std::shared_ptr<FileLoader> FileLoader::GetLoader(std::shared_ptr<casacore::ImageInterface<float>> image, const std::string& filename) {
    if (image) {
        return std::make_shared<ImagePtrLoader>(image, filename);
    } else {
        spdlog::error("Fail to assign an image pointer!");
        return nullptr;
    }
}

FileLoader::FileLoader(const std::string& filename, const std::string& directory, bool is_gz, bool is_generated)
    : _filename(filename),
      _directory(directory),
      _is_gz(is_gz),
      _is_generated(is_generated),
      _modify_time(0),
      _support_aips_beam(false),
      _is_history_beam(false),
      _num_dims(0),
      _has_pixel_mask(false),
      _stokes_cdelt(0) {
    // Set initial modify time
    ImageUpdated();
}

bool FileLoader::CanOpenFile(std::string& /*error*/) {
    return true;
}

void FileLoader::OpenFile(const std::string& hdu) {
    AllocateImage(hdu);

    // Normalize the upper/lower cases of BUNIT string from header
    if (_image) {
        casacore::String bunit = _image->units().getName();
        NormalizeUnit(bunit);
        if (bunit != _image->units().getName() && casacore::UnitVal::check(bunit)) {
            _image->setUnits(casacore::Unit(bunit));
        }
    }
}

typename FileLoader::ImageRef FileLoader::GetImage(bool check_data_type) {
    if (!_image) {
        OpenFile(_hdu);
    }

    if (_image && check_data_type && (_data_type != _image->dataType()) && (_image->imageType() == "TempImage")) {
        // Check for CasaLoader workaround for non-float data; does not copy data into new image (for file list only)
        if (IsComplexDataType()) {
            throw(casacore::AipsError("Use image arithmetic to open images with complex data."));
        } else {
            throw(casacore::AipsError("Data type not supported."));
        }
    }

    return _image;
}

void FileLoader::UnlockedCloseImageIfUpdated() {
    // Close image if updated when only the loader owns
    try {
        if (_image.use_count() == 1 && ImageUpdated()) {
            _image->tempClose();
        }
    } catch (const casacore::AipsError& err) {
        // The file may have been deleted
        spdlog::warn("Cannot check whether the image has changed: {}", err.getMesg());
    }
}

bool FileLoader::ImageUpdated() {
    // Do not close compressed image, or run getstat on generated image (no filename, in memory only) or
    // LEL ImageExpr (directory is set, filename is LEL expression)
    if (_is_gz || _is_generated || !_directory.empty()) {
        return false;
    }

    casacore::File ccfile(_filename);
    auto updated_time = ccfile.modifyTime();
    return _modify_time.exchange(updated_time) != updated_time;
}

void FileLoader::CloseImageIfUpdated() {
    // An image in use cannot be closed, so do not wait for it. A moment calculation can hold the mutex for minutes.
    std::unique_lock<std::mutex> ulock(_image_mutex, std::try_to_lock);
    if (ulock.owns_lock()) {
        UnlockedCloseImageIfUpdated();
    }
}

bool FileLoader::HasData(FileInfo::Data dl) const {
    switch (dl) {
        case FileInfo::Data::Image:
            return true;
        case FileInfo::Data::XY:
            return _num_dims >= 2;
        case FileInfo::Data::XYZ:
            return _num_dims >= 3;
        case FileInfo::Data::XYZW:
            return _num_dims >= 4;
        case FileInfo::Data::MASK: {
            return _has_pixel_mask;
        }
        default:
            break;
    }

    return false;
}

casacore::DataType FileLoader::GetDataType() {
    return _data_type;
}

bool FileLoader::IsComplexDataType() {
    return (_data_type == casacore::DataType::TpComplex) || (_data_type == casacore::DataType::TpDComplex);
}

casacore::IPosition FileLoader::GetShape() {
    return _image_shape;
}

AxesInfo FileLoader::GetAxes() {
    return _axes;
}

DimsInfo FileLoader::GetDims() {
    return _dims;
}

std::shared_ptr<casacore::CoordinateSystem> FileLoader::GetCoordinateSystem(const StokesSource& stokes_source) {
    if (stokes_source.IsOriginalImage()) {
        return _coord_sys;
    } else {
        auto image = GetStokesImage(stokes_source);
        if (image) {
            return std::shared_ptr<casacore::CoordinateSystem>(static_cast<casacore::CoordinateSystem*>(image->coordinates().clone()));
        }
    }
    return std::make_shared<casacore::CoordinateSystem>();
}

bool FileLoader::FindCoordinateAxes(std::string& message) {
    // Set image shape, axes and dimensions. Spectral axis may or may not be z axis.

    if (!HasData(FileInfo::Data::Image)) {
        message = "Image has no data.";
        return false;
    }

    // Dimension check
    if (_num_dims < 2 || _num_dims > 4) {
        message = "Image must be 2D, 3D, or 4D.";
        return false;
    }

    if (_coord_sys->nPixelAxes() != _num_dims) {
        message = "Error loading image: number of coordinate pixel axes does not match image shape.";
        return false;
    }

    int z_axis(-1), spectral_axis(-1), stokes_axis(-1);
    std::vector<int> render_axes, spatial_axes{-1, -1};

    // Get spectral and stokes axis
    spectral_axis = _coord_sys->spectralAxisNumber();
    stokes_axis = _coord_sys->polarizationAxisNumber();

    // Set render axes are the first two axes that are not stokes
    for (int i = 0; i < _num_dims && render_axes.size() < 2; ++i) {
        if (i != stokes_axis) {
            render_axes.push_back(i);
        }
    }

    if (render_axes.size() < 2) {
        message = "Image must have two render axes.";
        return false;
    }

    // Find spatial axes
    if (_coord_sys->hasDirectionCoordinate()) {
        auto tmp_axes = _coord_sys->directionAxesNumbers();
        spatial_axes[0] = tmp_axes[0];
        spatial_axes[1] = tmp_axes[1];
    } else if (_coord_sys->hasLinearCoordinate()) {
        auto tmp_axes = _coord_sys->linearAxesNumbers();
        for (int i = 0; i < casacore::min(tmp_axes.size(), 2); ++i) { // Assume the first two linear axes are spatial axes, if any
            spatial_axes[i] = tmp_axes[i];
        }
    }

    // 2D image
    if (_num_dims == 2) {
        // Keep Z axis and Stokes axis defaults of -1
        _axes = AxesInfo(render_axes, spatial_axes, spectral_axis);
        // Keep depth and num_stokes defaults of 1
        _dims = DimsInfo(_axes, _image_shape);
        return true;
    }

    // Cope with incomplete/invalid headers for 3D, 4D images
    bool no_spectral(spectral_axis < 0), no_stokes(stokes_axis < 0);
    if ((no_spectral && no_stokes) && (_num_dims == 3)) {
        // assume third is spectral with no stokes
        spectral_axis = 2;
    }

    if ((no_spectral || no_stokes) && (_num_dims == 4)) {
        if (no_spectral && !no_stokes) { // stokes is known
            spectral_axis = (stokes_axis == 3 ? 2 : 3);
        } else if (!no_spectral && no_stokes) { // spectral is known
            stokes_axis = (spectral_axis == 3 ? 2 : 3);
        } else { // neither is known
            // guess by shape (max 4 stokes)
            if (_image_shape(2) > 4) {
                spectral_axis = 2;
                stokes_axis = 3;
            } else if (_image_shape(3) > 4) {
                spectral_axis = 3;
                stokes_axis = 2;
            }

            if ((spectral_axis < 0) && (stokes_axis < 0)) {
                // could not guess, assume [spectral, stokes]
                spectral_axis = 2;
                stokes_axis = 3;
            }
        }
    }

    // Z axis is non-render axis that is not stokes (if any)
    for (size_t i = 0; i < _num_dims; ++i) {
        if ((i != render_axes[0]) && (i != render_axes[1]) && (i != stokes_axis)) {
            z_axis = i;
            break;
        }
    }

    size_t num_stokes = DimsInfo::FromAxis(stokes_axis, _image_shape);

    // save stokes types with respect to the stokes index
    if (_stokes_cdelt != 0) {
        for (int i = 0; i < num_stokes; ++i) {
            int stokes_fits_value = _stokes_crval + (i + 1 - _stokes_crpix) * _stokes_cdelt;
            int stokes_value;
            if (Stokes::ConvertFits(stokes_fits_value, stokes_value)) {
                auto stokes_type = static_cast<CARTA::PolarizationType>(stokes_value);
                _stokes_indices[stokes_type] = i;
                _stokes_types[i] = stokes_type;
            }
        }
    }

    _axes = AxesInfo(render_axes, spatial_axes, spectral_axis, z_axis, stokes_axis);
    _dims = DimsInfo(_axes, _image_shape);

    return true;
}

std::unique_lock<std::mutex> FileLoader::GetImageLock() {
    return std::unique_lock{_image_mutex};
}

StokesSlicer FileLoader::GetImageSlicer(const AxisRange& z_range, int stokes) {
    return GetImageSlicer(_dims.x_range, _dims.y_range, z_range, stokes);
}

StokesSlicer FileLoader::GetImageSlicer(const AxisRange& x_range, const AxisRange& y_range, const AxisRange& z_range, int stokes) {
    // Set stokes source for the image loader
    StokesSource stokes_source(stokes, z_range, x_range, y_range);

    // Slicer to apply z range and stokes to image shape
    // Start with entire image
    casacore::IPosition start(_image_shape.size());
    start = 0;
    casacore::IPosition end(_image_shape);
    end -= 1; // last position, not length

    // Slice x axis
    if (_axes.x >= 0) {
        start(_axes.x) = x_range.from;
        end(_axes.x) = x_range.to;
    }

    // Slice y axis
    if (_axes.y >= 0) {
        start(_axes.y) = y_range.from;
        end(_axes.y) = y_range.to;
    }

    // Slice z axis
    if (_axes.z >= 0) {
        start(_axes.z) = z_range.from;
        end(_axes.z) = z_range.to;
    }

    // Slice stokes axis
    if (_axes.stokes >= 0) {
        start(_axes.stokes) = stokes;
        end(_axes.stokes) = stokes;
    }

    // slicer for image data
    casacore::Slicer section(start, end, casacore::Slicer::endIsLast);
    return StokesSlicer(stokes_source, section);
}

casacore::Slicer FileLoader::GetLoaderSlicer(const StokesSlicer& stokes_slicer) {
    auto source = stokes_slicer.stokes_source;
    if (source.IsOriginalImage()) {
        return stokes_slicer.slicer;
    }

    // Adjust slicer for image computed from this Stokes source
    auto start = stokes_slicer.slicer.start();
    auto end = stokes_slicer.slicer.end();

    if (_axes.x >= 0) {
        start(_axes.x) = 0;
        end(_axes.x) = source.x_range.to - source.x_range.from;
    }

    if (_axes.y >= 0) {
        start(_axes.y) = 0;
        end(_axes.y) = source.y_range.to - source.y_range.from;
    }

    if (_axes.z >= 0) {
        start(_axes.z) = 0;
        end(_axes.z) = source.z_range.to - source.z_range.from;
    }

    if (_axes.stokes >= 0) {
        start(_axes.stokes) = 0;
        end(_axes.stokes) = 0;
    }
    return casacore::Slicer(start, end, stokes_slicer.slicer.stride(), casacore::Slicer::endIsLast);
}

bool FileLoader::GetChannel(const int z_index, const int stokes_index, float* data) {
    StokesSlicer stokes_slicer = GetImageSlicer(AxisRange(z_index), stokes_index);
    return GetSlice(stokes_slicer, data);
}

bool FileLoader::GetSlice(const StokesSlicer& stokes_slicer, float* data) {
    StokesSource stokes_source = stokes_slicer.stokes_source;
    casacore::Slicer slicer = GetLoaderSlicer(stokes_slicer);

    casacore::Array<float> data_as_array(slicer.length(), data, casacore::StorageInitPolicy::SHARE);

    bool data_ok(false);

    // Get the opened casacore image or computed stokes image
    ImageRef image;
    try {
        image = GetStokesImage(stokes_source);
    } catch (const casacore::AipsError& err) {
        // The image may have been closed, and cannot be opened again
        spdlog::error("Error opening image: {}", err.getMesg());
    } catch (const std::bad_alloc&) {
        spdlog::error("Not enough memory to open the image.");
    }

    if (!image) {
        return false;
    }

    std::lock_guard<std::mutex> lguard(_image_mutex);

    try {
        auto image_type = image->imageType();
        if (image_type == "CartaFitsImage") {
            // Use cfitsio for slice
            data_ok = image->doGetSlice(data_as_array, slicer);
        } else if (image_type == "ImageExpr") {
            // Use ImageExpr for slice
            casacore::Array<float> slice_data;
            image->doGetSlice(slice_data, slicer);

            if (image->isMasked()) {
                // Get mask data
                casacore::Array<bool> mask_data;
                image->getMaskSlice(mask_data, slicer);

                if (mask_data.shape() == slice_data.shape()) {
                    // Reset the pixel value as NaN if its mask is false
                    casacore::Array<float>::iterator slice_data_iter = slice_data.begin();
                    casacore::Array<bool>::iterator mask_data_iter = mask_data.begin();
                    for (; slice_data_iter != slice_data.end(); ++slice_data_iter, ++mask_data_iter) {
                        if (!*mask_data_iter) {
                            *slice_data_iter = FLOAT_NAN;
                        }
                    }
                }
            }

            data_as_array = slice_data; // copy from reference
            data_ok = true;
        } else if (image_type == "RebinImage") {
            // For PV preview, image coordinate system and headers only.
            // Data is rebinned and accessed in PvPreviewCube.
            data_ok = true;
        } else {
            // Get data slice with mask applied.
            // Apply slicer to image first to get appropriate cursor, and use read-only iterator
            casacore::SubImage<float> subimage(*image, slicer);
            casacore::RO_MaskedLatticeIterator<float> lattice_iter(subimage);

            for (lattice_iter.reset(); !lattice_iter.atEnd(); ++lattice_iter) {
                casacore::Array<float> cursor_data = lattice_iter.cursor();

                if (image->isMasked()) {
                    casacore::Array<float> masked_data(cursor_data); // reference the same storage
                    const casacore::Array<bool> cursor_mask = lattice_iter.getMask();

                    // Apply cursor mask to cursor data: set masked values to NaN.
                    // booleans are used to delete copy of data if necessary
                    bool del_mask_ptr;
                    const bool* pCursorMask = cursor_mask.getStorage(del_mask_ptr);

                    bool del_data_ptr;
                    float* pMaskedData = masked_data.getStorage(del_data_ptr);

                    for (size_t i = 0; i < cursor_data.nelements(); ++i) {
                        if (!pCursorMask[i]) {
                            pMaskedData[i] = FLOAT_NAN;
                        }
                    }

                    // free storage for cursor arrays
                    cursor_mask.freeStorage(pCursorMask, del_mask_ptr);
                    masked_data.putStorage(pMaskedData, del_data_ptr);
                }

                casacore::IPosition cursor_shape(lattice_iter.cursorShape());
                casacore::IPosition cursor_position(lattice_iter.position());
                casacore::Slicer cursor_slicer(cursor_position, cursor_shape); // where to put the data
                data_as_array(cursor_slicer) = cursor_data;
            }
            data_ok = true;
        }
    } catch (casacore::AipsError& err) {
        spdlog::error("Error loading image data: {}", err.getMesg());
    } catch (const std::bad_alloc&) {
        spdlog::error("Not enough memory to load image data.");
    }

    // Release the image pointer
    image.reset();
    // Check this after releasing the pointer, but while the lock is held
    UnlockedCloseImageIfUpdated();

    return data_ok;
}

bool FileLoader::GetSubImage(const StokesSlicer& stokes_slicer, casacore::SubImage<float>& sub_image) {
    std::lock_guard<std::mutex> lguard(_image_mutex);
    return UnlockedGetSubImage(stokes_slicer, sub_image);
}

bool FileLoader::GetSubImage(const StokesRegion& stokes_region, casacore::SubImage<float>& sub_image) {
    std::lock_guard<std::mutex> lguard(_image_mutex);
    return UnlockedGetSubImage(stokes_region, sub_image);
}

bool FileLoader::GetSubImage(
    const casacore::Slicer& slicer, const casacore::LattRegionHolder& region, casacore::SubImage<float>& sub_image) {
    std::lock_guard<std::mutex> lguard(_image_mutex);
    return UnlockedGetSubImage(slicer, region, sub_image);
}

bool FileLoader::UnlockedGetSubImage(const StokesSlicer& stokes_slicer, casacore::SubImage<float>& sub_image) {
    StokesSource stokes_source = stokes_slicer.stokes_source;
    casacore::Slicer slicer = GetLoaderSlicer(stokes_slicer);

    // Get the opened casacore image or computed stokes image
    auto image = UnlockedGetStokesImage(stokes_source);
    if (!image) {
        return false;
    }

    // Get SubImage from Slicer
    sub_image = casacore::SubImage<float>(*(image.get()), slicer);
    return true;
}

bool FileLoader::UnlockedGetSubImage(const StokesRegion& stokes_region, casacore::SubImage<float>& sub_image) {
    StokesSource stokes_source = stokes_region.stokes_source;
    casacore::LattRegionHolder region = stokes_region.image_region;

    // Get the opened casacore image or computed stokes image
    auto image = UnlockedGetStokesImage(stokes_source);
    if (!image) {
        return false;
    }

    // Get SubImage from image region
    sub_image = casacore::SubImage<float>(*(image.get()), region);
    return true;
}

bool FileLoader::UnlockedGetSubImage(
    const casacore::Slicer& slicer, const casacore::LattRegionHolder& region, casacore::SubImage<float>& sub_image) {
    auto image = GetImage();
    if (!image) {
        return false;
    }

    auto temp_image = casacore::SubImage<float>(*(image.get()), region);
    sub_image = casacore::SubImage<float>(temp_image, slicer);
    return true;
}

bool FileLoader::GetBeams(std::vector<CARTA::Beam>& beams, std::string& error) {
    // Obtains beam table from ImageInfo
    bool success(false);
    if (_is_gz && IsHistoryBeam() && !_history_beam.isNull()) {
        beams.push_back(Message::Beam(
            -1, -1, _history_beam.getMajor("arcsec"), _history_beam.getMinor("arcsec"), _history_beam.getPA(casacore::Unit("deg"))));
    } else {
        try {
            auto image = GetImage();
            if (!image) {
                return success;
            }

            casacore::ImageInfo image_info = image->imageInfo();
            if (!image_info.hasBeam()) {
                error = "Image has no beam information.";
                return success;
            }

            if (image_info.hasSingleBeam()) {
                casacore::GaussianBeam gaussian_beam = image_info.restoringBeam();
                beams.push_back(Message::Beam(-1, -1, gaussian_beam.getMajor("arcsec"), gaussian_beam.getMinor("arcsec"),
                    gaussian_beam.getPA(casacore::Unit("deg"))));
            } else {
                casacore::ImageBeamSet beam_set = image_info.getBeamSet();
                casacore::GaussianBeam gaussian_beam;
                for (unsigned int stokes = 0; stokes < beam_set.nstokes(); ++stokes) {
                    for (unsigned int chan = 0; chan < beam_set.nchan(); ++chan) {
                        gaussian_beam = beam_set.getBeam(chan, stokes);
                        beams.push_back(Message::Beam(chan, stokes, gaussian_beam.getMajor("arcsec"), gaussian_beam.getMinor("arcsec"),
                            gaussian_beam.getPA(casacore::Unit("deg"))));
                    }
                }
            }
            success = true;
        } catch (casacore::AipsError& err) {
            error = "Image beam error: " + err.getMesg();
        }
    }

    return success;
}

const casacore::IPosition FileLoader::GetStatsDataShape(FileInfo::Data ds) {
    throw casacore::AipsError("getStatsDataShape not implemented in this loader");
}

std::unique_ptr<casacore::ArrayBase> FileLoader::GetStatsData(FileInfo::Data ds) {
    throw casacore::AipsError("getStatsData not implemented in this loader");
}

void FileLoader::LoadStats2DBasic(FileInfo::Data ds) {
    if (HasData(ds)) {
        const casacore::IPosition& stat_dims = GetStatsDataShape(ds);

        // We can handle 2D, 3D and 4D in the same way
        if ((_num_dims == 2 && stat_dims.size() == 0) || (_num_dims == 3 && stat_dims.isEqual(casacore::IPosition(1, _dims.depth))) ||
            (_num_dims == 4 && stat_dims.isEqual(casacore::IPosition(2, _dims.depth, _dims.num_stokes)))) {
            auto data = GetStatsData(ds);

            switch (ds) {
                case FileInfo::Data::STATS_2D_MAX: {
                    auto it = static_cast<casacore::Array<casacore::Float>*>(data.get())->begin();
                    for (size_t s = 0; s < _dims.num_stokes; s++) {
                        for (size_t z = 0; z < _dims.depth; z++) {
                            _z_stats[s][z].basic_stats[CARTA::StatsType::Max] = *it++;
                        }
                    }
                    break;
                }
                case FileInfo::Data::STATS_2D_MIN: {
                    auto it = static_cast<casacore::Array<casacore::Float>*>(data.get())->begin();
                    for (size_t s = 0; s < _dims.num_stokes; s++) {
                        for (size_t z = 0; z < _dims.depth; z++) {
                            _z_stats[s][z].basic_stats[CARTA::StatsType::Min] = *it++;
                        }
                    }
                    break;
                }
                case FileInfo::Data::STATS_2D_SUM: {
                    auto it = static_cast<casacore::Array<casacore::Float>*>(data.get())->begin();
                    for (size_t s = 0; s < _dims.num_stokes; s++) {
                        for (size_t z = 0; z < _dims.depth; z++) {
                            _z_stats[s][z].basic_stats[CARTA::StatsType::Sum] = *it++;
                        }
                    }
                    break;
                }
                case FileInfo::Data::STATS_2D_SUMSQ: {
                    auto it = static_cast<casacore::Array<casacore::Float>*>(data.get())->begin();
                    for (size_t s = 0; s < _dims.num_stokes; s++) {
                        for (size_t z = 0; z < _dims.depth; z++) {
                            _z_stats[s][z].basic_stats[CARTA::StatsType::SumSq] = *it++;
                        }
                    }
                    break;
                }
                case FileInfo::Data::STATS_2D_NANS: {
                    auto it = static_cast<casacore::Array<casacore::Int64>*>(data.get())->begin();
                    for (size_t s = 0; s < _dims.num_stokes; s++) {
                        for (size_t z = 0; z < _dims.depth; z++) {
                            _z_stats[s][z].basic_stats[CARTA::StatsType::NanCount] = *it++;
                        }
                    }
                    break;
                }
                default:
                    break;
            }
        }
    }
}

void FileLoader::LoadStats2DHist() {
    FileInfo::Data ds = FileInfo::Data::STATS_2D_HIST;

    if (HasData(ds)) {
        const casacore::IPosition& stat_dims = GetStatsDataShape(ds);
        size_t num_bins = stat_dims[0];

        // We can handle 2D, 3D and 4D in the same way
        if ((_num_dims == 2 && stat_dims.isEqual(casacore::IPosition(1, num_bins))) ||
            (_num_dims == 3 && stat_dims.isEqual(casacore::IPosition(2, num_bins, _dims.depth))) ||
            (_num_dims == 4 && stat_dims.isEqual(casacore::IPosition(3, num_bins, _dims.depth, _dims.num_stokes)))) {
            auto data = GetStatsData(ds);
            auto stats_data = static_cast<casacore::Array<casacore::Int64>*>(data.get());
            auto it = stats_data->begin();

            for (size_t s = 0; s < _dims.num_stokes; s++) {
                for (size_t z = 0; z < _dims.depth; z++) {
                    _z_stats[s][z].histogram_bins.resize(num_bins);
                    for (size_t b = 0; b < num_bins; b++) {
                        _z_stats[s][z].histogram_bins[b] = *it++;
                    }
                }
            }
        }
    }
}

// TODO: untested

void FileLoader::LoadStats2DPercent() {
    FileInfo::Data dsr = FileInfo::Data::RANKS;
    FileInfo::Data dsp = FileInfo::Data::STATS_2D_PERCENT;

    if (HasData(dsp) && HasData(dsr)) {
        const casacore::IPosition& dims_vals = GetStatsDataShape(dsp);
        const casacore::IPosition& dims_ranks = GetStatsDataShape(dsr);

        size_t num_ranks = dims_ranks[0];

        // We can handle 2D, 3D and 4D in the same way
        if ((_num_dims == 2 && dims_vals.isEqual(casacore::IPosition(1, num_ranks))) ||
            (_num_dims == 3 && dims_vals.isEqual(casacore::IPosition(2, num_ranks, _dims.depth))) ||
            (_num_dims == 4 && dims_vals.isEqual(casacore::IPosition(3, num_ranks, _dims.depth, _dims.num_stokes)))) {
            auto ranks_data = GetStatsData(dsr);
            auto ranks = static_cast<casacore::Array<casacore::Float>*>(ranks_data.get());
            auto stats_data = GetStatsData(dsp);
            auto data = static_cast<casacore::Array<casacore::Float>*>(stats_data.get());

            auto it = data->begin();
            auto itr = ranks->begin();

            for (size_t s = 0; s < _dims.num_stokes; s++) {
                for (size_t z = 0; z < _dims.depth; z++) {
                    _z_stats[s][z].percentiles.resize(num_ranks);
                    _z_stats[s][z].percentile_ranks.resize(num_ranks);
                    for (size_t r = 0; r < num_ranks; r++) {
                        _z_stats[s][z].percentiles[r] = *it++;
                        _z_stats[s][z].percentile_ranks[r] = *itr++;
                    }
                }
            }
        }
    }
}

void FileLoader::LoadStats3DBasic(FileInfo::Data ds) {
    if (HasData(ds)) {
        const casacore::IPosition& stat_dims = GetStatsDataShape(ds);

        // We can handle 3D and 4D in the same way
        if ((_num_dims == 3 && stat_dims.size() == 0) || (_num_dims == 4 && stat_dims.isEqual(casacore::IPosition(1, _dims.num_stokes)))) {
            auto data = GetStatsData(ds);

            switch (ds) {
                case FileInfo::Data::STATS_3D_MAX: {
                    auto it = static_cast<casacore::Array<casacore::Float>*>(data.get())->begin();
                    for (size_t s = 0; s < _dims.num_stokes; s++) {
                        _cube_stats[s].basic_stats[CARTA::StatsType::Max] = *it++;
                    }
                    break;
                }
                case FileInfo::Data::STATS_3D_MIN: {
                    auto it = static_cast<casacore::Array<casacore::Float>*>(data.get())->begin();
                    for (size_t s = 0; s < _dims.num_stokes; s++) {
                        _cube_stats[s].basic_stats[CARTA::StatsType::Min] = *it++;
                    }
                    break;
                }
                case FileInfo::Data::STATS_3D_SUM: {
                    auto it = static_cast<casacore::Array<casacore::Float>*>(data.get())->begin();
                    for (size_t s = 0; s < _dims.num_stokes; s++) {
                        _cube_stats[s].basic_stats[CARTA::StatsType::Sum] = *it++;
                    }
                    break;
                }
                case FileInfo::Data::STATS_3D_SUMSQ: {
                    auto it = static_cast<casacore::Array<casacore::Float>*>(data.get())->begin();
                    for (size_t s = 0; s < _dims.num_stokes; s++) {
                        _cube_stats[s].basic_stats[CARTA::StatsType::SumSq] = *it++;
                    }
                    break;
                }
                case FileInfo::Data::STATS_3D_NANS: {
                    auto it = static_cast<casacore::Array<casacore::Int64>*>(data.get())->begin();
                    for (size_t s = 0; s < _dims.num_stokes; s++) {
                        _cube_stats[s].basic_stats[CARTA::StatsType::NanCount] = *it++;
                    }
                    break;
                }
                default:
                    break;
            }
        }
    }
}

void FileLoader::LoadStats3DHist() {
    FileInfo::Data ds = FileInfo::Data::STATS_3D_HIST;

    if (HasData(ds)) {
        const casacore::IPosition& stat_dims = GetStatsDataShape(ds);
        size_t num_bins = stat_dims[0];

        // We can handle 3D and 4D in the same way
        if ((_num_dims == 3 && stat_dims.isEqual(casacore::IPosition(1, num_bins))) ||
            (_num_dims == 4 && stat_dims.isEqual(casacore::IPosition(2, num_bins, _dims.num_stokes)))) {
            auto stats_data = GetStatsData(ds);
            auto data = static_cast<casacore::Array<casacore::Int64>*>(stats_data.get());
            auto it = data->begin();

            for (size_t s = 0; s < _dims.num_stokes; s++) {
                _cube_stats[s].histogram_bins.resize(num_bins);
                for (size_t b = 0; b < num_bins; b++) {
                    _cube_stats[s].histogram_bins[b] = *it++;
                }
            }
        }
    }
}

// TODO: untested

void FileLoader::LoadStats3DPercent() {
    FileInfo::Data dsr = FileInfo::Data::RANKS;
    FileInfo::Data dsp = FileInfo::Data::STATS_2D_PERCENT;

    if (HasData(dsp) && HasData(dsr)) {
        const casacore::IPosition& dims_vals = GetStatsDataShape(dsp);
        const casacore::IPosition& dims_ranks = GetStatsDataShape(dsr);

        size_t nranks = dims_ranks[0];

        // We can handle 3D and 4D in the same way
        if ((_num_dims == 3 && dims_vals.isEqual(casacore::IPosition(1, nranks))) ||
            (_num_dims == 4 && dims_vals.isEqual(casacore::IPosition(2, nranks, _dims.num_stokes)))) {
            auto ranks_data = GetStatsData(dsr);
            auto ranks = static_cast<casacore::Array<casacore::Float>*>(ranks_data.get());
            auto stats_data = GetStatsData(dsp);
            auto data = static_cast<casacore::Array<casacore::Float>*>(stats_data.get());

            auto it = data->begin();
            auto itr = ranks->begin();

            for (size_t s = 0; s < _dims.num_stokes; s++) {
                _cube_stats[s].percentiles.resize(nranks);
                _cube_stats[s].percentile_ranks.resize(nranks);
                for (size_t r = 0; r < nranks; r++) {
                    _cube_stats[s].percentiles[r] = *it++;
                    _cube_stats[s].percentile_ranks[r] = *itr++;
                }
            }
        }
    }
}

void FileLoader::LoadImageStats(bool load_percentiles) {
    _z_stats.resize(_dims.num_stokes);
    for (size_t s = 0; s < _dims.num_stokes; s++) {
        _z_stats[s].resize(_dims.depth);
    }
    _cube_stats.resize(_dims.num_stokes);

    // Remove this check when we drop support for the old schema.
    // We assume that checking for only one of these datasets is sufficient.
    bool full(HasData(FileInfo::Data::STATS_2D_SUM));
    double sum, sum_sq, min, max;
    uint64_t num_pixels;

    if (HasData(FileInfo::Data::STATS)) {
        if (HasData(FileInfo::Data::STATS_2D)) {
            LoadStats2DBasic(FileInfo::Data::STATS_2D_MAX);
            LoadStats2DBasic(FileInfo::Data::STATS_2D_MIN);
            if (full) {
                LoadStats2DBasic(FileInfo::Data::STATS_2D_SUM);
                LoadStats2DBasic(FileInfo::Data::STATS_2D_SUMSQ);
            }
            LoadStats2DBasic(FileInfo::Data::STATS_2D_NANS);

            LoadStats2DHist();

            if (load_percentiles) {
                LoadStats2DPercent();
            }

            double flux_factor = FluxDensityFactor();
            int image_plane_size = _dims.width * _dims.height;

            // If we loaded all the 2D stats successfully, assume all channel stats are valid
            for (size_t s = 0; s < _dims.num_stokes; s++) {
                for (size_t z = 0; z < _dims.depth; z++) {
                    auto& stats = _z_stats[s][z].basic_stats;
                    if (full) {
                        num_pixels = image_plane_size - stats[CARTA::StatsType::NanCount];
                        sum = stats[CARTA::StatsType::Sum];
                        sum_sq = stats[CARTA::StatsType::SumSq];
                        min = stats[CARTA::StatsType::Min];
                        max = stats[CARTA::StatsType::Max];

                        stats[CARTA::StatsType::NumPixels] = num_pixels;
                        stats[CARTA::StatsType::Mean] = sum / num_pixels;
                        stats[CARTA::StatsType::Sigma] = sqrt((sum_sq - (sum * sum / num_pixels)) / (num_pixels - 1));
                        stats[CARTA::StatsType::RMS] = sqrt(sum_sq / num_pixels);
                        stats[CARTA::StatsType::Extrema] = (abs(min) > abs(max) ? min : max);
                        stats[CARTA::StatsType::FluxDensity] = num_pixels > 0 ? sum * flux_factor : DOUBLE_NAN;

                        _z_stats[s][z].full = true;
                    }
                    _z_stats[s][z].valid = true;
                }
            }
        }

        if (HasData(FileInfo::Data::STATS_3D)) {
            LoadStats3DBasic(FileInfo::Data::STATS_3D_MAX);
            LoadStats3DBasic(FileInfo::Data::STATS_3D_MIN);
            if (full) {
                LoadStats3DBasic(FileInfo::Data::STATS_3D_SUM);
                LoadStats3DBasic(FileInfo::Data::STATS_3D_SUMSQ);
            }
            LoadStats3DBasic(FileInfo::Data::STATS_3D_NANS);

            LoadStats3DHist();

            if (load_percentiles) {
                LoadStats3DPercent();
            }

            double flux_factor = FluxDensityFactor();
            int image_cube_size = _dims.width * _dims.height * _dims.depth;

            // If we loaded all the 3D stats successfully, assume all cube stats are valid
            for (size_t s = 0; s < _dims.num_stokes; s++) {
                auto& stats = _cube_stats[s].basic_stats;
                if (full) {
                    num_pixels = image_cube_size - stats[CARTA::StatsType::NanCount];
                    sum = stats[CARTA::StatsType::Sum];
                    sum_sq = stats[CARTA::StatsType::SumSq];
                    min = stats[CARTA::StatsType::Min];
                    max = stats[CARTA::StatsType::Max];

                    stats[CARTA::StatsType::NumPixels] = num_pixels;
                    stats[CARTA::StatsType::Mean] = sum / num_pixels;
                    stats[CARTA::StatsType::Sigma] = sqrt((sum_sq - (sum * sum / num_pixels)) / (num_pixels - 1));
                    stats[CARTA::StatsType::RMS] = sqrt(sum_sq / num_pixels);
                    stats[CARTA::StatsType::Extrema] = (abs(min) > abs(max) ? min : max);
                    stats[CARTA::StatsType::FluxDensity] = num_pixels > 0 ? sum * flux_factor : DOUBLE_NAN;

                    _cube_stats[s].full = true;
                }
                _cube_stats[s].valid = true;
            }
        }
    }
}

FileInfo::ImageStats& FileLoader::GetImageStats(int current_stokes, int z) {
    if (!Stokes::IsComputed(current_stokes)) { // Note: loader cache does not support the computed stokes
        return (z >= 0 ? _z_stats[current_stokes][z] : _cube_stats[current_stokes]);
    }
    return _empty_stats;
}

bool FileLoader::GetCursorSpectralData(std::vector<float>& data, int stokes, int cursor_x, int count_x, int cursor_y, int count_y) {
    // Must be implemented in subclasses
    return false;
}

bool FileLoader::UseRegionSpectralData(const casacore::IPosition& region_shape) {
    // Must be implemented in subclasses; should call before GetRegionSpectralData
    return false;
}

bool FileLoader::GetRegionSpectralData(int region_id, const AxisRange& z_range, int stokes,
    const casacore::ArrayLattice<casacore::Bool>& mask, const casacore::IPosition& origin,
    std::map<CARTA::StatsType, std::vector<double>>& results, float& progress) {
    // Must be implemented in subclasses
    return false;
}

void FileLoader::RemoveRegionSpectralData(int region_id) {
    // Implemented in subclasses that keep data for regions
}

bool FileLoader::GetDownsampledRasterData(std::vector<float>& data, int z, int stokes, CARTA::ImageBounds& bounds, int mip) {
    // Must be implemented in subclasses
    return false;
}

bool FileLoader::HasMip(int mip) const {
    return false;
}

bool FileLoader::UseTileCache() const {
    return false;
}

std::string FileLoader::GetFileName() {
    return _filename;
}

double FileLoader::FluxDensityFactor() {
    // Not under the image mutex in Hdf5Loader::GetRegionSpectralData, so it does not close the image
    std::call_once(_flux_density_factor_flag, [&]() {
        try {
            auto image = GetImage();
            std::vector<double> result;
            // One factor for all channels needs one beam
            if (image && !image->imageInfo().hasMultipleBeams() && ComputeFluxDensityFromSum(*image, {1.0}, {1.0}, result) &&
                result.size() == 1) {
                _flux_density_factor = result[0];
            }
        } catch (const casacore::AipsError& err) {
            spdlog::warn("Cannot compute flux density factor: {}", err.getMesg());
        }
    });
    return _flux_density_factor;
}

bool FileLoader::GetStokesTypeIndex(const CARTA::PolarizationType& stokes_type, int& stokes_index) {
    try {
        stokes_index = _stokes_indices.at(stokes_type);
        return true;
    } catch (const std::out_of_range& e) {
        return false;
    }
}

bool FileLoader::GetStokesType(const int& stokes_index, CARTA::PolarizationType& stokes_type) {
    try {
        stokes_type = _stokes_types.at(stokes_index);
        return true;
    } catch (const std::out_of_range& e) {
        return false;
    }
}

typename FileLoader::ImageRef FileLoader::GetStokesImage(const StokesSource& stokes_source) {
    if (stokes_source.IsOriginalImage()) {
        return GetImage();
    }

    std::lock_guard<std::mutex> lguard(_image_mutex);
    return UnlockedGetStokesImage(stokes_source);
}

typename FileLoader::ImageRef FileLoader::UnlockedGetStokesImage(const StokesSource& stokes_source) {
    if (stokes_source.IsOriginalImage()) {
        return GetImage();
    }

    if (_stokes_source != stokes_source) {
        // compute new stokes image with respect to the channel range
        carta::PolarizationCalculator polarization_calculator(
            GetImage(), _axes, _dims, AxisRange(stokes_source.z_range), AxisRange(stokes_source.x_range), AxisRange(stokes_source.y_range));

        if (stokes_source.stokes == CARTA::PolarizationType::Ptotal) {
            _computed_stokes_image = polarization_calculator.ComputeTotalPolarizedIntensity();
        } else if (stokes_source.stokes == CARTA::PolarizationType::PFtotal) {
            _computed_stokes_image = polarization_calculator.ComputeTotalFractionalPolarizedIntensity();
        } else if (stokes_source.stokes == CARTA::PolarizationType::Plinear) {
            _computed_stokes_image = polarization_calculator.ComputePolarizedIntensity();
        } else if (stokes_source.stokes == CARTA::PolarizationType::PFlinear) {
            _computed_stokes_image = polarization_calculator.ComputeFractionalPolarizedIntensity();
        } else if (stokes_source.stokes == CARTA::PolarizationType::Pangle) {
            _computed_stokes_image = polarization_calculator.ComputePolarizedAngle();
        } else {
            spdlog::error("Unknown computed stokes index {}", stokes_source.stokes);
            _computed_stokes_image = nullptr;
        }
        _stokes_source = stokes_source;
    }
    return _computed_stokes_image;
}

void FileLoader::SetStokesCrval(float stokes_crval) {
    _stokes_crval = stokes_crval;
}

void FileLoader::SetStokesCrpix(float stokes_crpix) {
    _stokes_crpix = stokes_crpix;
}

void FileLoader::SetStokesCdelt(int stokes_cdelt) {
    _stokes_cdelt = stokes_cdelt;
}

bool FileLoader::SaveFile(const CARTA::FileType type, const std::string& output_filename, std::string& message) {
    // Override in ExprLoader to save LEL image
    return false;
}

void FileLoader::SetAipsBeamSupport(bool support) {
    _support_aips_beam = support;
}

bool FileLoader::GetAipsBeamSupport() {
    return _support_aips_beam;
}
