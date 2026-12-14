/* This file is part of the CARTA Image Viewer: https://github.com/CARTAvis/carta-backend
   Copyright 2018- Academia Sinica Institute of Astronomy and Astrophysics (ASIAA),
   Associated Universities, Inc. (AUI) and the Inter-University Institute for Data Intensive Astronomy (IDIA)
   SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "ZarrStores.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <limits>
#include <system_error>
#include <utility>

#include <casacore/casa/aipstype.h>
#include <spdlog/spdlog.h>

#include "ZarrContext.h"

namespace fs = std::filesystem;

namespace carta {

namespace {

bool NamesAnUntestedVersion(const carta::zarr::SchemaProbeResult& probed) {
    return std::any_of(probed.diagnostics.begin(), probed.diagnostics.end(),
        [](const carta::zarr::Diagnostic& diagnostic) { return diagnostic.code == carta::zarr::DiagnosticCode::untested_schema_version; });
}

// CARTA's axes, which must also be the first axes of the image's logical order
constexpr std::array<carta::zarr::AxisRole, 4> CARTA_AXIS_ROLES{carta::zarr::AxisRole::spatial_x, carta::zarr::AxisRole::spatial_y,
    carta::zarr::AxisRole::spectral, carta::zarr::AxisRole::polarization};

std::string AxisNames(const std::vector<carta::zarr::AxisDescriptor>& axes) {
    std::string names;
    for (const auto& axis : axes) {
        names += (names.empty() ? "" : ", ") + axis.name;
    }
    return names;
}

// Absolute path with symlinks resolved, so that two names for one store share an entry
std::string CanonicalPath(const std::string& path) {
    std::error_code error;
    const auto resolved = fs::canonical(fs::path(path), error);
    return error ? path : resolved.string();
}

// The names of Zarr v2 and v3 metadata files
constexpr std::array<const char*, 5> METADATA_FILES{"zarr.json", ".zgroup", ".zarray", ".zattrs", ".zmetadata"};

struct MetadataFiles {
    // The folder has a Zarr metadata file at its root
    bool any = false;
    // The store or a node just below its root has a metadata file that is not a regular file, such as a
    // named pipe. Reading a named pipe waits until something writes to it, so the file list would hang.
    bool special = false;
};

MetadataFiles FindMetadataFiles(const fs::path& store) {
    std::error_code error;
    bool has_metadata = false;
    const auto is_special = [&](const fs::path& folder) {
        for (const auto* name : METADATA_FILES) {
            if (!fs::exists(fs::symlink_status(folder / name, error))) {
                continue;
            }
            has_metadata = true;
            if (!fs::is_regular_file(fs::status(folder / name, error))) {
                return true;
            }
        }
        return false;
    };
    if (is_special(store)) {
        return {true, true};
    }
    // A folder without metadata at its root is not a store. Its subfolders are not read, which keeps the file
    // list fast.
    if (!has_metadata) {
        return {false, false};
    }
    for (fs::directory_iterator it(store, error), end; !error && it != end; it.increment(error)) {
        if (it->is_directory(error) && is_special(it->path())) {
            return {true, true};
        }
    }
    return {true, false};
}

// Whether the node of image `id` has its own metadata file. Consolidated metadata in the root can name an
// image whose node was removed later. Such an image would be listed, but it would not open.
bool HasNodeMetadata(const fs::path& store, const std::string& id) {
    std::error_code error;
    return fs::is_regular_file(store / id / "zarr.json", error) || fs::is_regular_file(store / id / ".zarray", error);
}

std::int64_t DirectoryTime(const std::string& path) {
    std::error_code error;
    const auto time = fs::last_write_time(fs::path(path), error);
    return error ? 0 : static_cast<std::int64_t>(time.time_since_epoch().count());
}

} // namespace

std::optional<casacore::IPosition> CartaShape(const std::vector<carta::zarr::AxisDescriptor>& image_axes, std::string& reason) {
    // Reads come back in the image's logical order, so it has to be CARTA's order, with time last
    const auto rank = image_axes.size();
    bool in_carta_order = rank == CARTA_AXIS_ROLES.size() || rank == CARTA_AXIS_ROLES.size() + 1;
    for (std::size_t index = 0; in_carta_order && index < CARTA_AXIS_ROLES.size(); ++index) {
        in_carta_order = image_axes[index].role == CARTA_AXIS_ROLES[index];
    }
    if (in_carta_order && rank > CARTA_AXIS_ROLES.size()) {
        in_carta_order = image_axes.back().role == carta::zarr::AxisRole::time;
    }
    if (!in_carta_order) {
        reason = "XRADIO image axes (" + AxisNames(image_axes) + ") are not spatial X, spatial Y, spectral, polarization and time";
        return std::nullopt;
    }
    if (rank > CARTA_AXIS_ROLES.size() && image_axes.back().length != 1) {
        reason = "CARTA backend currently supports only XRADIO images with a singleton time axis";
        return std::nullopt;
    }

    casacore::IPosition shape(CARTA_AXIS_ROLES.size(), 0);
    for (std::size_t index = 0; index < CARTA_AXIS_ROLES.size(); ++index) {
        const auto& axis = image_axes[index];
        if (axis.length == 0) {
            reason = "XRADIO image has an empty axis: " + axis.name;
            return std::nullopt;
        }
        // An axis one pixel across has no pixel scale, and casacore refuses a direction increment of zero
        if (index < 2 && axis.length == 1) {
            reason = "XRADIO image has a spatial axis one pixel across, which has no pixel scale: " + axis.name;
            return std::nullopt;
        }
        if (axis.length > static_cast<std::uint64_t>(std::numeric_limits<casacore::Int>::max())) {
            reason = "XRADIO image dimension is too large for CARTA";
            return std::nullopt;
        }
        shape[index] = static_cast<casacore::Int>(axis.length);
    }
    return shape;
}

std::optional<casacore::IPosition> CartaShape(const carta::zarr::ImageDescriptor& descriptor, std::string& reason) {
    auto shape = CartaShape(descriptor.axes, reason);
    if (!shape) {
        return std::nullopt;
    }
    if (!(descriptor.direction || descriptor.aperture) || !descriptor.spectral || !descriptor.polarization) {
        reason = "XRADIO image is missing a required coordinate descriptor";
        return std::nullopt;
    }
    // Equal samples along a spatial axis also leave no pixel scale, on the sky or the aperture plane
    const auto& increments = descriptor.direction ? descriptor.direction->increment : descriptor.aperture->increment;
    for (const double increment : increments) {
        if (increment == 0.0) {
            reason = std::string("XRADIO image has ") + (descriptor.direction ? "a direction" : "an aperture") +
                     " axis with no increment, so no pixel scale";
            return std::nullopt;
        }
    }
    return shape;
}

ZarrOffer OfferedImages(const carta::zarr::DatasetDescriptor& dataset) {
    ZarrOffer offer;
    std::string carta_refusal;
    std::string library_refusal;
    for (const auto& entry : dataset.images) {
        if (!entry.openable) {
            // carta-zarr gives the reason in its first diagnostic
            auto reason = entry.diagnostics.empty() ? std::string("carta-zarr will not open it") : entry.diagnostics.front().message;
            if (library_refusal.empty()) {
                library_refusal = reason;
            }
            offer.refused.push_back({entry.id, std::move(reason)});
            continue;
        }
        std::string reason;
        if (CartaShape(entry.axes, reason)) {
            offer.ids.push_back(entry.id);
            continue;
        }
        if (carta_refusal.empty()) {
            carta_refusal = reason;
        }
        offer.refused.push_back({entry.id, std::move(reason)});
    }
    if (offer.ids.empty()) {
        if (!carta_refusal.empty()) {
            offer.why_not_openable = carta_refusal;
        } else if (!library_refusal.empty()) {
            offer.why_not_openable = library_refusal;
        } else {
            offer.why_not_openable = "XRADIO dataset contains no image variables";
        }
    }
    return offer;
}

ZarrStores::ZarrStores(std::size_t capacity, std::chrono::seconds ttl) : _capacity(std::max<std::size_t>(capacity, 1)), _ttl(ttl) {}

ZarrStores& ZarrStores::Instance() {
    static ZarrStores stores(ZARR_STORES_SIZE, ZARR_STORES_TTL);
    return stores;
}

std::shared_ptr<const ZarrStoreProbe> ZarrStores::Probe(const std::string& path) {
    const auto key = CanonicalPath(path);
    const auto directory_mtime = DirectoryTime(key);
    {
        std::scoped_lock lock(_mutex);
        auto found = _records.find(key);
        if (found != _records.end()) {
            if ((Clock::now() - found->second.probed_at) <= _ttl && found->second.directory_mtime == directory_mtime) {
                _queue.remove(key);
                _queue.push_front(key);
                return found->second.probe;
            }
            _records.erase(found);
            _queue.remove(key);
        }
    }

    // Opened without the lock, since it walks the store; if two callers open the same path, the later one is kept
    auto [probe, keep] = ProbeUncached(key);
    if (!keep) {
        return probe;
    }

    std::scoped_lock lock(_mutex);
    if (_records.find(key) == _records.end()) {
        if (_records.size() >= _capacity) {
            _records.erase(_queue.back());
            _queue.pop_back();
        }
        _queue.push_front(key);
    }
    _records[key] = Record{directory_mtime, Clock::now(), probe};
    return probe;
}

ZarrStores::Probed ZarrStores::ProbeUncached(const std::string& path) {
    auto probe = std::make_shared<ZarrStoreProbe>();
    probe->path = path;
    std::error_code error;
    // Only a directory can be a store
    if (!fs::is_directory(fs::path(path), error)) {
        return {probe, false};
    }
    const auto metadata = FindMetadataFiles(fs::path(path));
    if (!metadata.any) {
        return {probe, false};
    }
    if (metadata.special) {
        spdlog::debug("Not reading {}: a Zarr metadata file in it is not a regular file", path);
        return {probe, true};
    }

    auto dataset = carta::zarr::Dataset::Open(GetZarrProbeContext(), path);
    if (!dataset) {
        const auto code = dataset.error().code;
        // Nothing there, or not Zarr
        if (code == carta::zarr::ErrorCode::not_found || code == carta::zarr::ErrorCode::not_zarr) {
            return {probe, true};
        }
        // A store that would not open is listed as an image if the XRADIO profile recognizes it as a malformed one. It is
        // also listed if it names a schema version carta-zarr is not tested with, because that schema may name its images
        // differently. Anything else is not an image store.
        const auto probed = carta::zarr::ProbeSchema(path, carta::zarr::kXradioImageSchema);
        if (probed && (probed.value().kind == carta::zarr::SchemaMatchKind::invalid || NamesAnUntestedVersion(probed.value()))) {
            probe->is_zarr = true;
            probe->why_not_openable = dataset.error().message;
        }
        return {probe, true};
    }

    probe->is_zarr = true;
    auto offer = OfferedImages(dataset.value().descriptor());
    const auto missing = std::remove_if(offer.ids.begin(), offer.ids.end(), [&](const std::string& id) {
        if (HasNodeMetadata(fs::path(path), id)) {
            return false;
        }
        offer.refused.push_back({id, "the image has no metadata file, although the consolidated metadata names it"});
        return true;
    });
    offer.ids.erase(missing, offer.ids.end());
    if (offer.ids.empty() && offer.why_not_openable.empty()) {
        offer.why_not_openable = "XRADIO dataset contains no image whose metadata file exists";
    }
    for (const auto& refused : offer.refused) {
        spdlog::debug("Not offering Zarr image {} in {}: {}", refused.id, path, refused.reason);
    }
    probe->offered = std::move(offer.ids);
    probe->refused = std::move(offer.refused);
    probe->why_not_openable = std::move(offer.why_not_openable);
    probe->dataset = std::move(dataset.value());
    return {probe, true};
}

ZarrStoreSize ZarrStoreProbe::Size() const {
    std::scoped_lock lock(_size_mutex);
    if (_size) {
        return *_size;
    }

    // We do not measure a store that does not open, because walking a large store has no time limit.
    // We also do not measure a store whose size carta-zarr cannot tell. The size of the directory itself
    // would then look like the size of the store.
    ZarrStoreSize size;
    if (dataset) {
        auto measured = dataset->Size();
        if (!measured) {
            spdlog::debug("Could not measure the Zarr store {}: {}", path, measured.error().message);
        } else if (measured.value().bytes <= static_cast<std::uint64_t>(std::numeric_limits<int64_t>::max())) {
            size.bytes = static_cast<int64_t>(measured.value().bytes);
            size.declared = measured.value().basis == carta::zarr::SizeBasis::declared;
        }
    }
    _size = size;
    return size;
}

std::optional<ZarrOpenedImage> ZarrStoreProbe::OpenImage(const std::string& id, std::string& reason, ZarrUse use) const {
    if (!dataset) {
        reason = "Failed to open XRADIO dataset: " + (why_not_openable.empty() ? std::string("not an image store") : why_not_openable);
        return std::nullopt;
    }
    if (id.empty() && offered.empty()) {
        reason = why_not_openable;
        return std::nullopt;
    }
    // With no id, open the first offered image. The file list also shows that image first.
    const auto& image_id = id.empty() ? offered.front() : id;
    if (std::find(offered.begin(), offered.end(), image_id) == offered.end()) {
        reason = "XRADIO image '" + image_id + "' is not offered";
        const auto found =
            std::find_if(refused.begin(), refused.end(), [&](const ZarrOffer::Refused& entry) { return entry.id == image_id; });
        if (found != refused.end()) {
            reason += ": " + found->reason;
        }
        return std::nullopt;
    }

    std::shared_ptr<const carta::zarr::Context> context;
    std::optional<carta::zarr::Dataset> shared;
    if (use == ZarrUse::display) {
        context = GetZarrContext();
        auto opened = carta::zarr::Dataset::Open(*context, path);
        if (!opened) {
            reason = "Failed to open XRADIO dataset: " + opened.error().message;
            return std::nullopt;
        }
        shared = std::move(opened.value());
    }
    auto image = (shared ? *shared : *dataset).OpenImage(image_id);
    if (!image) {
        reason = "Failed to open XRADIO image '" + image_id + "': " + image.error().message;
        return std::nullopt;
    }
    auto shape = CartaShape(image.value().descriptor(), reason);
    if (!shape) {
        return std::nullopt;
    }
    return ZarrOpenedImage{std::move(image.value()), std::move(context), *shape};
}

void ZarrStores::Clear() {
    std::scoped_lock lock(_mutex);
    _records.clear();
    _queue.clear();
}

} // namespace carta
