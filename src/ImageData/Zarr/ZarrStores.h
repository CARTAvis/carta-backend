/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#ifndef CARTA_SRC_IMAGEDATA_ZARR_ZARRSTORES_H_
#define CARTA_SRC_IMAGEDATA_ZARR_ZARRSTORES_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <carta-zarr/carta_zarr.h>
#include <casacore/casa/Arrays/IPosition.h>

namespace carta {

constexpr std::chrono::seconds ZARR_STORES_TTL(30);
constexpr std::size_t ZARR_STORES_SIZE = 512;

struct ZarrStoreSize {
    int64_t bytes = 0;
    // The uncompressed size declared in the metadata, because the bytes on disk could not be measured
    bool declared = false;
};

// Checks whether CARTA can display an image. If it can, returns the shape in CARTA's order: spatial X,
// spatial Y, spectral, polarization. If it cannot, returns nothing and sets `reason`.
//
// carta-zarr reads in the image's logical axis order, so that order must be CARTA's order. After CARTA's
// four axes, the image may have one more axis, a time axis of length one. Every axis length must be above
// zero and fit CARTA's 32-bit limit.
//
// The file list calls this with the listing's axes before it offers an image. The image calls it with its
// descriptor before it opens. Both use the same check, so they agree.
std::optional<casacore::IPosition> CartaShape(const std::vector<carta::zarr::AxisDescriptor>& axes, std::string& reason);
// The same check for an opened image. An opened image must also have a spectral coordinate and a
// polarization coordinate. A sky image must have a direction coordinate. An image of the aperture plane
// must have an aperture coordinate instead.
std::optional<casacore::IPosition> CartaShape(const carta::zarr::ImageDescriptor& descriptor, std::string& reason);

// The images of a dataset that CARTA offers, from the listing alone. The file list shows them, and an image
// opened without an id opens the first.
struct ZarrOffer {
    struct Refused {
        std::string id;
        std::string reason;
    };

    // The images CARTA can display, in the library's order, which puts its default first
    std::vector<std::string> ids;
    // Every other image, with the reason
    std::vector<Refused> refused;
    // Why no image can be opened, if none is offered: CARTA's reason first, then carta-zarr's, then that there is no image
    std::string why_not_openable;
};

ZarrOffer OfferedImages(const carta::zarr::DatasetDescriptor& dataset);

// What an image is opened for
enum class ZarrUse {
    // Reads pixels through the shared context and its cache
    DISPLAY,
    // Reads only metadata. It uses the store the probe opened, with the probe context.
    // So it sees the store as it was when the probe opened it, until the probe expires.
    FILE_INFO
};

// An image of a store, opened as CARTA displays it
struct ZarrOpenedImage {
    // The shared context the image was opened with; see GetZarrContext. Null for ZarrUse::FILE_INFO.
    // It is declared before the image, so that the image is destroyed first, as in CartaZarrImage.
    std::shared_ptr<const carta::zarr::Context> context;
    carta::zarr::Image image;
    // In CARTA's order; see CartaShape
    casacore::IPosition shape;
};

// What the backend knows about a path when it checks the path for a Zarr store
struct ZarrStoreProbe {
    // True for a Zarr image store. A store that carta-zarr opens is always an image store.
    // A store that does not open counts if the XRADIO image schema recognizes it as a malformed image, or if it names
    // a schema version carta-zarr is not tested with. The file list still lists such a store, so that opening it shows
    // the reason.
    // False for a plain folder, a file, or a Zarr store that does not hold images.
    bool is_zarr = false;
    // Set when the store opened. It is opened with the probe context, so it keeps no chunks.
    std::optional<carta::zarr::Dataset> dataset;
    // The images CARTA offers, the default first
    std::vector<std::string> offered;
    // The other images, with the reason
    std::vector<ZarrOffer::Refused> refused;
    // Why no image can be opened: the store will not open, or it offers none
    std::string why_not_openable;

    // The size of the store, measured on first use and then kept; zero for a store that will not open
    ZarrStoreSize Size() const;
    // Opens image `id`, which must be offered. With no id, it opens the first offered image.
    // For ZarrUse::DISPLAY, it opens the store again with the shared context, so that reads use the shared cache.
    // If CARTA cannot display the image, it returns nothing and sets `reason`.
    std::optional<ZarrOpenedImage> OpenImage(const std::string& id, std::string& reason, ZarrUse use = ZarrUse::DISPLAY) const;

    // The store's absolute path with symlinks resolved
    std::string path;

private:
    mutable std::mutex _size_mutex;
    mutable std::optional<ZarrStoreSize> _size;
};

// The Zarr stores this process has opened. Each store is kept for ZARR_STORES_TTL.
// The file list, the file info, the choice of loader and the image all ask the same questions about a path:
// is it a Zarr image store, which images does it offer, and how large is it. This class answers them once
// for each path, and all of them share the result. An image for display opens its store again; see OpenImage.
//
// An entry also expires when the directory's own timestamp changes. That only catches changes to its
// entry list, not writes deeper in the store.
class ZarrStores {
public:
    ZarrStores(std::size_t capacity, std::chrono::seconds ttl);

    // Shared by all sessions
    static ZarrStores& Instance();

    std::shared_ptr<const ZarrStoreProbe> Probe(const std::string& path);

    // For tests
    void Clear();

private:
    using Clock = std::chrono::steady_clock;

    struct Record {
        std::int64_t directory_mtime = 0;
        Clock::time_point probed_at;
        std::shared_ptr<const ZarrStoreProbe> probe;
    };

    struct Probed {
        std::shared_ptr<const ZarrStoreProbe> probe;
        // False for a file, and for a folder without Zarr metadata. Probing it again is cheap, so it is not kept.
        bool keep = false;
    };

    static Probed ProbeUncached(const std::string& path);

    const std::size_t _capacity;
    const std::chrono::seconds _ttl;
    std::mutex _mutex;
    std::unordered_map<std::string, Record> _records;
    std::list<std::string> _queue; // most recently used first
};

} // namespace carta

#endif // CARTA_SRC_IMAGEDATA_ZARR_ZARRSTORES_H_
