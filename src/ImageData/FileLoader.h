/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_FILELOADER_H_
#define CARTA_SRC_IMAGEDATA_FILELOADER_H_

#include <limits>
#include <memory>
#include <mutex>
#include <string>

#include <casacore/casa/Utilities/DataType.h>
#include <casacore/images/Images/ImageInterface.h>
#include <casacore/images/Images/SubImage.h>

#include <carta-protobuf/defs.pb.h>
#include <carta-protobuf/enums.pb.h>

#include "ImageData/FileInfo.h"
#include "Util/Casacore.h"
#include "Util/Stokes.h"

namespace carta {

struct StokesSlicer {
    StokesSource stokes_source;
    casacore::Slicer slicer;

    StokesSlicer() {}
    StokesSlicer(StokesSource stokes_source_, casacore::Slicer slicer_) : stokes_source(stokes_source_), slicer(slicer_) {}
};

struct StokesRegion {
    StokesSource stokes_source;
    casacore::ImageRegion image_region;

    StokesRegion() {}
    StokesRegion(StokesSource stokes_source_, casacore::ImageRegion image_region_)
        : stokes_source(stokes_source_), image_region(image_region_) {}
};

class FileLoader {
public:
    using ImageRef = std::shared_ptr<casacore::ImageInterface<float>>;

    // directory only for ExprLoader, is_gz only for FitsLoader
    FileLoader(const std::string& filename, const std::string& directory = "", bool is_gz = false, bool is_generated = false);
    virtual ~FileLoader() = default;

    static std::shared_ptr<FileLoader> GetLoader(const std::string& filename, const std::string& directory = "");
    // Access an image from the memory, not from the disk
    static std::shared_ptr<FileLoader> GetLoader(std::shared_ptr<casacore::ImageInterface<float>> image, const std::string& filename);

    // check for mirlib (MIRIAD) error; returns true for other image types
    virtual bool CanOpenFile(std::string& error);
    // Open and close file
    virtual void OpenFile(const std::string& hdu);
    // Check to see if the file has a particular HDU/group/table/etc
    virtual bool HasData(FileInfo::Data ds) const;

    // Whether to set image beam from history headers
    void SetAipsBeamSupport(bool support);
    bool GetAipsBeamSupport();

    // If not in use, temp close image to prevent caching
    // This function acquires an image lock
    void CloseImageIfUpdated();

    // Check whether the image has been modified on disk
    // This function acquires an image lock
    bool ImageUpdated();

    // Return the opened casacore image or its class name
    ImageRef GetImage(bool check_data_type = true);
    casacore::DataType GetDataType();
    bool IsComplexDataType();

    // Return the opened casacore image or computed stokes image
    ImageRef GetStokesImage(const StokesSource& stokes_source);

    // read beam subtable
    bool GetBeams(std::vector<CARTA::Beam>& beams, std::string& error);

    // Image shape and coordinate system axes
    casacore::IPosition GetShape();
    AxesInfo GetAxes();
    DimsInfo GetDims();
    std::shared_ptr<casacore::CoordinateSystem> GetCoordinateSystem(const StokesSource& stokes_source = StokesSource());
    bool FindCoordinateAxes(std::string& message);

    // Public function to obtain an image lock (temporary workaround for external components that manipulate image objects directly)
    std::unique_lock<std::mutex> GetImageLock();

    // Slicer for main image or computed stokes image (to be refactored)
    StokesSlicer GetImageSlicer(const AxisRange& z_range, int stokes);
    StokesSlicer GetImageSlicer(const AxisRange& x_range, const AxisRange& y_range, const AxisRange& z_range, int stokes);
    // Adjust slicer for original or computed image
    casacore::Slicer GetLoaderSlicer(const StokesSlicer& stokes_slicer);

    // Create a slicer for a single channel for this z and Stokes; assume data is allocated; forward to GetSlice
    bool GetChannel(const int z_index, const int stokes_index, float* data);

    // Slice image data (with mask applied); assume data is allocated
    bool GetSlice(const StokesSlicer& stokes_slicer, float* data);

    // SubImage
    bool GetSubImage(const StokesSlicer& stokes_slicer, casacore::SubImage<float>& sub_image);
    bool GetSubImage(const StokesRegion& stokes_region, casacore::SubImage<float>& sub_image);
    bool GetSubImage(const casacore::Slicer& slicer, const casacore::LattRegionHolder& region, casacore::SubImage<float>& sub_image);

    // Functions for a caller that has the image lock, such as to keep it until the SubImage is destroyed
    void UnlockedCloseImageIfUpdated();
    bool UnlockedGetSubImage(const StokesSlicer& stokes_slicer, casacore::SubImage<float>& sub_image);
    bool UnlockedGetSubImage(const StokesRegion& stokes_region, casacore::SubImage<float>& sub_image);
    bool UnlockedGetSubImage(
        const casacore::Slicer& slicer, const casacore::LattRegionHolder& region, casacore::SubImage<float>& sub_image);

    // Image Statistics
    // Load image statistics, if they exist, from the file
    virtual void LoadImageStats(bool load_percentiles = false);
    // Retrieve stats for a particular channel or all channels
    virtual FileInfo::ImageStats& GetImageStats(int current_stokes, int channel);

    // Spectral profiles for cursor and region
    virtual bool GetCursorSpectralData(std::vector<float>& data, int stokes, int cursor_x, int count_x, int cursor_y, int count_y);
    // Check if one can apply swizzled data under such image format and region condition
    virtual bool UseRegionSpectralData(const casacore::IPosition& region_shape);
    virtual bool GetRegionSpectralData(int region_id, const AxisRange& z_range, int stokes,
        const casacore::ArrayLattice<casacore::Bool>& mask, const casacore::IPosition& origin,
        std::map<CARTA::StatsType, std::vector<double>>& results, float& progress);
    // Remove what GetRegionSpectralData keeps for a region, or for ALL_REGIONS
    virtual void RemoveRegionSpectralData(int region_id);
    virtual bool GetDownsampledRasterData(std::vector<float>& data, int z, int stokes, CARTA::ImageBounds& bounds, int mip);
    virtual bool GetChunk(std::vector<float>& data, int& data_width, int& data_height, int min_x, int min_y, int z, int stokes);

    virtual bool HasMip(int mip) const;
    virtual bool UseTileCache() const;

    // Get the full name of image file
    std::string GetFileName();

    // Handle stokes type index
    virtual void SetStokesCrval(float stokes_crval);
    virtual void SetStokesCrpix(float stokes_crpix);
    virtual void SetStokesCdelt(int stokes_cdelt);
    virtual bool GetStokesTypeIndex(const CARTA::PolarizationType& stokes_type, int& stokes_index);
    virtual bool GetStokesType(const int& stokes_index, CARTA::PolarizationType& stokes_type);
    std::unordered_map<CARTA::PolarizationType, int> GetStokesIndices() {
        return _stokes_indices;
    };

    // Handle images created from LEL expression
    virtual bool SaveFile(const CARTA::FileType type, const std::string& output_filename, std::string& message);

    bool IsGenerated() {
        return _is_generated;
    };

    bool IsHistoryBeam() {
        return _is_history_beam;
    }

    void SetHistoryBeam(const casacore::GaussianBeam& history_beam) {
        // For compressed fits.gz, where this is determined from headers only
        _is_history_beam = true;
        _history_beam = history_beam;
    }

protected:
    // Full name and characteristics of the image file
    std::string _filename, _directory;
    std::string _hdu;
    bool _is_gz;
    bool _is_generated;
    unsigned int _modify_time;

    // AIPS HISTORY beam support
    bool _support_aips_beam;
    bool _is_history_beam;
    casacore::GaussianBeam _history_beam; // for compressed fits file info

    std::shared_ptr<casacore::ImageInterface<casacore::Float>> _image;
    mutable std::mutex _image_mutex; // Allow only one thread to read from the image (or some objects constructed from the image) at a time

    // Computed stokes image
    std::shared_ptr<casacore::ImageInterface<float>> _computed_stokes_image;
    StokesSource _stokes_source;

    // Save image properties
    casacore::IPosition _image_shape;
    size_t _num_dims;
    DimsInfo _dims;
    AxesInfo _axes;
    std::shared_ptr<casacore::CoordinateSystem> _coord_sys;
    bool _has_pixel_mask;
    casacore::DataType _data_type;

    // Storage for z-plane and cube statistics
    std::vector<std::vector<FileInfo::ImageStats>> _z_stats;
    std::vector<FileInfo::ImageStats> _cube_stats;
    FileInfo::ImageStats _empty_stats;

    // Storage for the stokes type vs. stokes index
    std::unordered_map<CARTA::PolarizationType, int> _stokes_indices;
    std::unordered_map<int, CARTA::PolarizationType> _stokes_types;
    float _stokes_crval;
    float _stokes_crpix;
    int _stokes_cdelt;

    // Return the shape of the specified stats dataset
    virtual const casacore::IPosition GetStatsDataShape(FileInfo::Data ds);

    // Return stats data as a casacore::Array of type casacore::Float or casacore::Int64
    virtual std::unique_ptr<casacore::ArrayBase> GetStatsData(FileInfo::Data ds);

    // Functions for loading individual types of statistics
    virtual void LoadStats2DBasic(FileInfo::Data ds);
    virtual void LoadStats2DHist();
    virtual void LoadStats2DPercent();
    virtual void LoadStats3DBasic(FileInfo::Data ds);
    virtual void LoadStats3DHist();
    virtual void LoadStats3DPercent();

    // Flux density of a sum of 1, so that flux density = sum * factor. The factor follows the image unit, as in
    // ComputeFluxDensity. It is NaN when the unit is not supported, or when the image has a beam per channel.
    double FluxDensityFactor();
    double _flux_density_factor = std::numeric_limits<double>::quiet_NaN();
    std::once_flag _flux_density_factor_flag;

    // Set the image object and its parameters
    virtual void AllocateImage(const std::string& hdu) = 0;

    // Functions with no image lock, to be used internally where a lock has already been acquired
    ImageRef UnlockedGetStokesImage(const StokesSource& stokes_source);
    bool UnlockedImageUpdated();
};

} // namespace carta

#endif // CARTA_SRC_IMAGEDATA_FILELOADER_H_
